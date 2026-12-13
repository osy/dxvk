/*
 * dxvk_d3d11_context_blt: the directx-native context blit.
 *
 * Build against a native build directory, e.g. build-blt:
 *   g++ -std=c++17 -O1 -o context_blt_test tests/native/context_blt_test.cpp \
 *     -Iinclude/native/windows -Iinclude/native/directx -ldl
 * Run:
 *   DXVK_WSI_DRIVER=Headless LD_LIBRARY_PATH=build-blt/src/dxgi \
 *     ./context_blt_test build-blt/src/d3d11/libdxvk_d3d11.so
 *
 * The library is opened at run time, so that one binary tests any build
 * and a build without the export fails as such.  Every check prints a
 * PASS or FAIL line; the exit status is the number of failures.
 */

#include <cmath>
#include <cstdarg>
#include <cstdio>
#include <cstdlib>
#include <cstring>
#include <vector>

#include <dlfcn.h>

#include <d3d11_3.h>

struct blt_rect {
  int32_t left, top, right, bottom;
};

typedef int32_t (*PFN_context_blt)(
  void* context, void* dst, uint32_t dst_subresource, const blt_rect* dst_rect,
  void* src, uint32_t src_subresource, const blt_rect* src_rect,
  uint32_t filter, uint32_t rotation);

enum : uint32_t { FILTER_POINT = 0u, FILTER_LINEAR = 1u };
enum : uint32_t { UNSPECIFIED = 0u, IDENTITY = 1u, ROTATE90 = 2u, ROTATE180 = 3u, ROTATE270 = 4u };

/* dxvk's Vulkan interop, as src/dxgi/dxgi_interfaces.h declares it,
 * with the Vulkan types left opaque */
MIDL_INTERFACE("5546cf8c-77e7-4341-b05d-8d4d5000e77d")
IDXGIVkInteropSurface : public IUnknown {
  virtual HRESULT STDMETHODCALLTYPE GetDevice(IUnknown** ppDevice) = 0;
  virtual HRESULT STDMETHODCALLTYPE GetVulkanImageInfo(void** pHandle, uint32_t* pLayout, void* pInfo) = 0;
};

MIDL_INTERFACE("e2ef5fa5-dc21-4af7-90c4-f67ef6a09324")
IDXGIVkInteropDevice1 : public IUnknown {
  virtual void STDMETHODCALLTYPE GetVulkanHandles(void**, void**, void**) = 0;
  virtual void STDMETHODCALLTYPE GetSubmissionQueue(void**, uint32_t*) = 0;
  virtual void STDMETHODCALLTYPE TransitionSurfaceLayout(IDXGIVkInteropSurface*, const void*, uint32_t, uint32_t) = 0;
  virtual void STDMETHODCALLTYPE FlushRenderingCommands() = 0;
  virtual void STDMETHODCALLTYPE LockSubmissionQueue() = 0;
  virtual void STDMETHODCALLTYPE ReleaseSubmissionQueue() = 0;
  virtual void STDMETHODCALLTYPE GetSubmissionQueue1(void**, uint32_t*, uint32_t*) = 0;
  virtual HRESULT STDMETHODCALLTYPE CreateTexture2DFromVkImage(
    const D3D11_TEXTURE2D_DESC1* pDesc, void* vkImage, ID3D11Texture2D** ppTexture2D) = 0;
};

__CRT_UUID_DECL(IDXGIVkInteropSurface, 0x5546cf8c,0x77e7,0x4341,0xb0,0x5d,0x8d,0x4d,0x50,0x00,0xe7,0x7d);
__CRT_UUID_DECL(IDXGIVkInteropDevice1, 0xe2ef5fa5,0xdc21,0x4af7,0x90,0xc4,0xf6,0x7e,0xf6,0xa0,0x93,0x24);

static PFN_D3D11_CREATE_DEVICE  pfnCreateDevice;
static PFN_context_blt          pfnBlt;

static int g_failures = 0;
static int g_checks = 0;

static void check(bool ok, const char* name, const char* fmt = "", ...) {
  g_checks++;

  if (!ok)
    g_failures++;

  printf("%s %s", ok ? "PASS" : "FAIL", name);

  if (!ok && fmt[0]) {
    va_list args;
    va_start(args, fmt);
    printf(": ");
    vprintf(fmt, args);
    va_end(args);
  }

  printf("\n");
}

struct Ctx {
  ID3D11Device*         device = nullptr;
  ID3D11DeviceContext*  ctx = nullptr;

  ~Ctx() {
    if (ctx) ctx->Release();
    if (device) device->Release();
  }
};

static bool create_device(Ctx& c) {
  D3D_FEATURE_LEVEL fl = D3D_FEATURE_LEVEL_11_0;
  return SUCCEEDED(pfnCreateDevice(nullptr, D3D_DRIVER_TYPE_HARDWARE, nullptr, 0,
    &fl, 1, D3D11_SDK_VERSION, &c.device, nullptr, &c.ctx));
}

template<typename T>
struct Ref {
  T* p = nullptr;
  ~Ref() { if (p) p->Release(); }
  T** operator & () { return &p; }
  T* operator -> () const { return p; }
  operator T* () const { return p; }
};

static ID3D11Texture2D* make_texture(Ctx& c, UINT w, UINT h, DXGI_FORMAT format,
    UINT bind, UINT samples = 1, UINT array = 1, const void* data = nullptr, UINT pitch = 0) {
  D3D11_TEXTURE2D_DESC desc = { };
  desc.Width = w;
  desc.Height = h;
  desc.MipLevels = 1;
  desc.ArraySize = array;
  desc.Format = format;
  desc.SampleDesc.Count = samples;
  desc.Usage = D3D11_USAGE_DEFAULT;
  desc.BindFlags = bind;

  D3D11_SUBRESOURCE_DATA init = { data, pitch, 0 };

  ID3D11Texture2D* tex = nullptr;

  if (FAILED(c.device->CreateTexture2D(&desc, data ? &init : nullptr, &tex)))
    return nullptr;

  return tex;
}

/* A render target cleared to transparent black. */
static ID3D11Texture2D* make_target(Ctx& c, UINT w, UINT h, DXGI_FORMAT format) {
  ID3D11Texture2D* tex = make_texture(c, w, h, format,
    D3D11_BIND_RENDER_TARGET | D3D11_BIND_SHADER_RESOURCE);

  if (!tex)
    return nullptr;

  Ref<ID3D11RenderTargetView> rtv;

  if (SUCCEEDED(c.device->CreateRenderTargetView(tex, nullptr, &rtv))) {
    const float zero[4] = { 0.0f, 0.0f, 0.0f, 0.0f };
    c.ctx->ClearRenderTargetView(rtv, zero);
  }

  return tex;
}

/* Subresource 0 of a single-sampled texture, rows packed, 4 bytes a texel. */
static std::vector<uint32_t> readback(Ctx& c, ID3D11Texture2D* tex) {
  D3D11_TEXTURE2D_DESC desc;
  tex->GetDesc(&desc);
  desc.Usage = D3D11_USAGE_STAGING;
  desc.BindFlags = 0;
  desc.CPUAccessFlags = D3D11_CPU_ACCESS_READ;
  desc.MiscFlags = 0;
  desc.MipLevels = 1;
  desc.ArraySize = 1;

  std::vector<uint32_t> result;
  Ref<ID3D11Texture2D> staging;

  if (FAILED(c.device->CreateTexture2D(&desc, nullptr, &staging)))
    return result;

  c.ctx->CopySubresourceRegion(staging, 0, 0, 0, 0, tex, 0, nullptr);

  D3D11_MAPPED_SUBRESOURCE map;

  if (FAILED(c.ctx->Map(staging, 0, D3D11_MAP_READ, 0, &map)))
    return result;

  result.resize(size_t(desc.Width) * desc.Height);

  for (UINT y = 0; y < desc.Height; y++)
    memcpy(&result[size_t(y) * desc.Width], static_cast<const char*>(map.pData) + y * map.RowPitch, desc.Width * 4);

  c.ctx->Unmap(staging, 0);
  return result;
}

static uint32_t rgba(uint32_t r, uint32_t g, uint32_t b, uint32_t a) {
  return r | (g << 8) | (b << 16) | (a << 24);
}

static bool near(uint32_t texel, uint32_t expected, int tolerance) {
  for (int i = 0; i < 32; i += 8) {
    int a = (texel >> i) & 0xff, b = (expected >> i) & 0xff;

    if (std::abs(a - b) > tolerance)
      return false;
  }

  return true;
}

/* The 4 x 2 source in which every texel has a colour of its own. */
static uint32_t small_texel(UINT x, UINT y) {
  return rgba(10 + 60 * x, 20 + 100 * y, 200, 255);
}

/* A 1280 x 720 picture whose texels tell where they are. */
static uint32_t big_texel(UINT x, UINT y) {
  return rgba(x & 0xff, y & 0xff, ((x >> 8) & 0xf) | ((y >> 8) << 4), 255);
}

static double srgb_encode(double v) {
  return v <= 0.0031308 ? v * 12.92 : 1.055 * std::pow(v, 1.0 / 2.4) - 0.055;
}

static void test_placement(Ctx& c, ID3D11Texture2D* src) {
  Ref<ID3D11Texture2D> dst;
  dst.p = make_target(c, 16, 16, DXGI_FORMAT_R8G8B8A8_UNORM);

  const blt_rect dr = { 4, 4, 12, 8 };
  HRESULT hr = pfnBlt(c.ctx, dst, 0, &dr, src, 0, nullptr, FILTER_POINT, IDENTITY);
  check(hr == S_OK, "placement.call", "hr %#x", unsigned(hr));

  auto img = readback(c, dst);
  bool inside = true;

  for (UINT y = 0; y < 4; y++) {
    for (UINT x = 0; x < 8; x++)
      inside &= img[(4 + y) * 16 + 4 + x] == small_texel(x / 2, y / 2);
  }

  check(inside, "placement.scaled", "top left %#x", img[4 * 16 + 4]);
  check(img[4 * 16 + 3] == 0 && img[7 * 16 + 12] == 0 && img[3 * 16 + 4] == 0 && img[8 * 16 + 4] == 0,
    "placement.outside_untouched");
}

static void test_turns(Ctx& c, ID3D11Texture2D* src) {
  static const struct {
    uint32_t rotation;
    const char* name;
    /* the source texel at the target's top left, top right, bottom left, bottom right */
    UINT tl[2], tr[2], bl[2], br[2];
    UINT w, h;
  } turns[] = {
    { ROTATE90,  "turn.rotate90",  { 3, 0 }, { 3, 1 }, { 0, 0 }, { 0, 1 }, 4, 8 },
    { ROTATE180, "turn.rotate180", { 3, 1 }, { 0, 1 }, { 3, 0 }, { 0, 0 }, 8, 4 },
    { ROTATE270, "turn.rotate270", { 0, 1 }, { 0, 0 }, { 3, 1 }, { 3, 0 }, 4, 8 },
    { UNSPECIFIED, "turn.unspecified", { 0, 0 }, { 3, 0 }, { 0, 1 }, { 3, 1 }, 8, 4 },
  };

  for (const auto& t : turns) {
    Ref<ID3D11Texture2D> dst;
    dst.p = make_target(c, t.w, t.h, DXGI_FORMAT_R8G8B8A8_UNORM);

    HRESULT hr = pfnBlt(c.ctx, dst, 0, nullptr, src, 0, nullptr, FILTER_POINT, t.rotation);
    auto img = readback(c, dst);

    bool ok = hr == S_OK
      && img[0] == small_texel(t.tl[0], t.tl[1])
      && img[t.w - 1] == small_texel(t.tr[0], t.tr[1])
      && img[(t.h - 1) * t.w] == small_texel(t.bl[0], t.bl[1])
      && img[(t.h - 1) * t.w + t.w - 1] == small_texel(t.br[0], t.br[1]);

    check(ok, t.name, "hr %#x tl %#x tr %#x bl %#x br %#x", unsigned(hr),
      img[0], img[t.w - 1], img[(t.h - 1) * t.w], img[(t.h - 1) * t.w + t.w - 1]);
  }
}

static void test_convert_rect(Ctx& c, ID3D11Texture2D* src) {
  Ref<ID3D11Texture2D> dst;
  dst.p = make_target(c, 4, 4, DXGI_FORMAT_B8G8R8A8_UNORM);

  const blt_rect sr = { 2, 0, 4, 2 };
  HRESULT hr = pfnBlt(c.ctx, dst, 0, nullptr, src, 0, &sr, FILTER_POINT, IDENTITY);
  auto img = readback(c, dst);

  /* bytes are B, G, R, A */
  check(hr == S_OK && img[0] == rgba(200, 20, 130, 255) && img[15] == rgba(200, 120, 190, 255),
    "convert.bgra_source_rect", "hr %#x %#x %#x", unsigned(hr), img[0], img[15]);
}

static void test_linear(Ctx& c, ID3D11Texture2D* src) {
  Ref<ID3D11Texture2D> dst;
  dst.p = make_target(c, 16, 2, DXGI_FORMAT_R8G8B8A8_UNORM);

  /* texels 0 and 1 of the top row, eight times as wide */
  const blt_rect sr = { 0, 0, 2, 1 };
  HRESULT hr = pfnBlt(c.ctx, dst, 0, nullptr, src, 0, &sr, FILTER_LINEAR, IDENTITY);
  auto img = readback(c, dst);

  int mid = img[8] & 0xff;
  check(hr == S_OK && mid > 15 && mid < 65, "linear.between_texels", "hr %#x red %d", unsigned(hr), mid);

  /* nothing from outside the rectangle: not texel 2 at its right edge,
   * not the second row below it */
  check(img[15] == small_texel(1, 0) && img[16 + 15] == small_texel(1, 0) && img[16] == small_texel(0, 0),
    "linear.rect_clamp", "%#x %#x %#x", img[15], img[16 + 15], img[16]);

  /* the same with a point filter takes whole texels */
  hr = pfnBlt(c.ctx, dst, 0, nullptr, src, 0, &sr, FILTER_POINT, IDENTITY);
  img = readback(c, dst);
  check(hr == S_OK && img[7] == small_texel(0, 0) && img[8] == small_texel(1, 0),
    "point.whole_texels", "%#x %#x", img[7], img[8]);
}

static void test_multisampled(Ctx& c, ID3D11Texture2D* src) {
  Ref<ID3D11Device1> device1;
  Ref<ID3D11DeviceContext1> ctx1;
  c.device->QueryInterface(__uuidof(ID3D11Device1), reinterpret_cast<void**>(&device1));
  c.ctx->QueryInterface(__uuidof(ID3D11DeviceContext1), reinterpret_cast<void**>(&ctx1));

  /* black in the left half, white in the right */
  {
    Ref<ID3D11Texture2D> ms, dst;
    ms.p = make_texture(c, 4, 2, DXGI_FORMAT_R8G8B8A8_UNORM, D3D11_BIND_RENDER_TARGET, 4);
    Ref<ID3D11RenderTargetView> rtv;
    c.device->CreateRenderTargetView(ms, nullptr, &rtv);

    const float black[4] = { 0, 0, 0, 1 }, white[4] = { 1, 1, 1, 1 };
    const D3D11_RECT right = { 2, 0, 4, 2 };
    c.ctx->ClearRenderTargetView(rtv, black);
    ctx1->ClearView(rtv, white, &right, 1);

    dst.p = make_target(c, 16, 2, DXGI_FORMAT_R8G8B8A8_UNORM);
    HRESULT hr = pfnBlt(c.ctx, dst, 0, nullptr, ms, 0, nullptr, FILTER_LINEAR, IDENTITY);
    auto img = readback(c, dst);

    /* x = 7: between texels 1 and 2, 3/8 of the way */
    int edge = img[7] & 0xff;
    check(hr == S_OK && img[0] == rgba(0, 0, 0, 255) && img[15] == rgba(255, 255, 255, 255) && edge > 64 && edge < 128,
      "ms.linear", "hr %#x %#x %#x edge %d", unsigned(hr), img[0], img[15], edge);

    const blt_rect left = { 0, 0, 2, 2 };
    hr = pfnBlt(c.ctx, dst, 0, nullptr, ms, 0, &left, FILTER_LINEAR, IDENTITY);
    img = readback(c, dst);
    check(hr == S_OK && img[15] == rgba(0, 0, 0, 255), "ms.linear_rect_clamp", "%#x", img[15]);
  }

  /* resolved, and not a destination */
  {
    Ref<ID3D11Texture2D> ms, dst;
    ms.p = make_texture(c, 8, 8, DXGI_FORMAT_R8G8B8A8_UNORM, D3D11_BIND_RENDER_TARGET, 4);
    Ref<ID3D11RenderTargetView> rtv;
    c.device->CreateRenderTargetView(ms, nullptr, &rtv);
    const float colour[4] = { 0.25f, 0.5f, 0.75f, 1.0f };
    c.ctx->ClearRenderTargetView(rtv, colour);

    dst.p = make_target(c, 8, 8, DXGI_FORMAT_R8G8B8A8_UNORM);
    HRESULT hr = pfnBlt(c.ctx, dst, 0, nullptr, ms, 0, nullptr, FILTER_POINT, IDENTITY);
    auto img = readback(c, dst);
    check(hr == S_OK && near(img[3 * 8 + 3], rgba(64, 128, 191, 255), 1), "ms.resolved", "%#x", img[27]);

    hr = pfnBlt(c.ctx, ms, 0, nullptr, src, 0, nullptr, FILTER_POINT, IDENTITY);
    check(hr == E_INVALIDARG, "refuse.ms_destination", "hr %#x", unsigned(hr));
  }

  /* each slice of a multisampled array is its own picture */
  {
    Ref<ID3D11Texture2D> ms, dst;
    ms.p = make_texture(c, 8, 8, DXGI_FORMAT_R8G8B8A8_UNORM, D3D11_BIND_RENDER_TARGET, 4, 2);
    const float colours[2][4] = { { 0.25f, 0.5f, 0.75f, 1.0f }, { 1.0f, 0.0f, 0.5f, 1.0f } };

    for (UINT slice = 0; slice < 2; slice++) {
      D3D11_RENDER_TARGET_VIEW_DESC rd = { };
      rd.Format = DXGI_FORMAT_R8G8B8A8_UNORM;
      rd.ViewDimension = D3D11_RTV_DIMENSION_TEXTURE2DMSARRAY;
      rd.Texture2DMSArray.FirstArraySlice = slice;
      rd.Texture2DMSArray.ArraySize = 1;
      Ref<ID3D11RenderTargetView> rtv;
      c.device->CreateRenderTargetView(ms, &rd, &rtv);
      c.ctx->ClearRenderTargetView(rtv, colours[slice]);
    }

    dst.p = make_target(c, 8, 8, DXGI_FORMAT_R8G8B8A8_UNORM);
    HRESULT hr = pfnBlt(c.ctx, dst, 0, nullptr, ms, 1, nullptr, FILTER_POINT, IDENTITY);
    auto img = readback(c, dst);
    check(hr == S_OK && near(img[27], rgba(255, 0, 128, 255), 1), "ms.array_slice1", "%#x", img[27]);

    hr = pfnBlt(c.ctx, dst, 0, nullptr, ms, 0, nullptr, FILTER_LINEAR, IDENTITY);
    img = readback(c, dst);
    check(hr == S_OK && near(img[27], rgba(64, 128, 191, 255), 1), "ms.array_slice0", "%#x", img[27]);
  }
}

static void test_typeless(Ctx& c) {
  const float fpx[4] = { 0.25f, 0.5f, 0.75f, 1.0f };
  Ref<ID3D11Texture2D> fsrc, dst, depth;
  fsrc.p = make_texture(c, 1, 1, DXGI_FORMAT_R32G32B32A32_TYPELESS, D3D11_BIND_SHADER_RESOURCE, 1, 1, fpx, sizeof(fpx));
  dst.p = make_texture(c, 4, 4, DXGI_FORMAT_R10G10B10A2_TYPELESS, D3D11_BIND_RENDER_TARGET | D3D11_BIND_SHADER_RESOURCE);

  HRESULT hr = pfnBlt(c.ctx, dst, 0, nullptr, fsrc, 0, nullptr, FILTER_POINT, IDENTITY);
  auto img = readback(c, dst);
  uint32_t v = img[2 * 4 + 2];
  int r = v & 0x3ff, g = (v >> 10) & 0x3ff, b = (v >> 20) & 0x3ff, a = v >> 30;
  check(hr == S_OK && std::abs(r - 256) <= 1 && std::abs(g - 512) <= 1 && std::abs(b - 767) <= 1 && a == 3,
    "typeless.float_to_rgb10a2", "hr %#x r %d g %d b %d a %d", unsigned(hr), r, g, b, a);

  /* an R32_TYPELESS depth buffer is no colour, either way */
  depth.p = make_texture(c, 4, 4, DXGI_FORMAT_R32_TYPELESS, D3D11_BIND_DEPTH_STENCIL | D3D11_BIND_SHADER_RESOURCE);
  check(pfnBlt(c.ctx, dst, 0, nullptr, depth, 0, nullptr, FILTER_POINT, IDENTITY) == E_INVALIDARG, "refuse.depth_source");
  check(pfnBlt(c.ctx, depth, 0, nullptr, fsrc, 0, nullptr, FILTER_POINT, IDENTITY) == E_INVALIDARG, "refuse.depth_destination");
}

/* 1280 x 720 onto 1920 x 1080 and turned onto 1080 x 1920, into 8-bit,
 * sRGB and 10-bit destinations.  With a point filter, destination texel X
 * shows source texel floor((X + 0.5) * 2 / 3).  Where that is an integer
 * the centre lies on a texel edge, and either neighbour is right. */
static bool shows(uint32_t texel, UINT ux, UINT uy, uint32_t (*expect)(UINT, UINT) ) {
  auto candidates = [] (UINT d, UINT* out) {
    out[0] = UINT((d + 0.5) * 2.0 / 3.0);
    return (2 * d + 1) % 3 == 0 && out[0] ? (out[1] = out[0] - 1, 2) : 1;
  };

  UINT cx[2], cy[2];
  int nx = candidates(ux, cx), ny = candidates(uy, cy);

  for (int i = 0; i < nx; i++) {
    for (int j = 0; j < ny; j++) {
      if (texel == expect(cx[i], cy[j]))
        return true;
    }
  }

  return false;
}

static void test_present_sizes(Ctx& c) {
  const UINT SW = 1280, SH = 720, DW = 1920, DH = 1080;
  std::vector<uint32_t> pixels(SW * SH);

  for (UINT y = 0; y < SH; y++) {
    for (UINT x = 0; x < SW; x++)
      pixels[y * SW + x] = big_texel(x, y);
  }

  Ref<ID3D11Texture2D> src;
  src.p = make_texture(c, SW, SH, DXGI_FORMAT_R8G8B8A8_UNORM, D3D11_BIND_SHADER_RESOURCE | D3D11_BIND_RENDER_TARGET,
    1, 1, pixels.data(), SW * 4);

  auto map = [] (UINT d) { return UINT((d + 0.5) * 2.0 / 3.0); };

  /* centres off the texel edges (d % 3 != 1) */
  static const UINT xs[] = { 0, 2, 3, 500, 959, 960, 1502, 1917, 1919 };
  static const UINT ys[] = { 0, 2, 333, 539, 540, 1001, 1077, 1079 };

  /* 8-bit: exact */
  {
    Ref<ID3D11Texture2D> dst;
    dst.p = make_target(c, DW, DH, DXGI_FORMAT_R8G8B8A8_UNORM);
    HRESULT hr = pfnBlt(c.ctx, dst, 0, nullptr, src, 0, nullptr, FILTER_POINT, IDENTITY);
    auto img = readback(c, dst);
    int bad = 0;

    for (UINT y = 0; y < DH; y++) {
      for (UINT x = 0; x < DW; x++)
        bad += !shows(img[y * DW + x], x, y, big_texel);
    }

    check(hr == S_OK && !bad, "present.1280x720_to_1920x1080_rgba8", "hr %#x %d texels wrong", unsigned(hr), bad);

    /* linear: same picture up to the filter, and differing from point somewhere */
    hr = pfnBlt(c.ctx, dst, 0, nullptr, src, 0, nullptr, FILTER_LINEAR, IDENTITY);
    auto lin = readback(c, dst);
    int differ = 0;

    for (size_t i = 0; i < lin.size(); i++)
      differ += lin[i] != img[i];

    check(hr == S_OK && differ > 0 && near(lin[540 * DW + 960], img[540 * DW + 960], 2),
      "present.linear_vs_point", "hr %#x %d differ", unsigned(hr), differ);
  }

  /* sRGB: the destination stores the encoding of the source value */
  {
    Ref<ID3D11Texture2D> dst;
    dst.p = make_target(c, DW, DH, DXGI_FORMAT_R8G8B8A8_UNORM_SRGB);
    HRESULT hr = pfnBlt(c.ctx, dst, 0, nullptr, src, 0, nullptr, FILTER_POINT, IDENTITY);
    auto img = readback(c, dst);
    int bad = 0;

    for (UINT y : ys) {
      for (UINT x : xs) {
        uint32_t s = big_texel(map(x), map(y)), e = 0;

        for (int i = 0; i < 24; i += 8)
          e |= uint32_t(std::lround(srgb_encode(((s >> i) & 0xff) / 255.0) * 255.0)) << i;

        bad += !near(img[y * DW + x], e | 0xff000000u, 1);
      }
    }

    check(hr == S_OK && !bad, "present.1280x720_to_1920x1080_srgb", "hr %#x %d texels wrong", unsigned(hr), bad);
  }

  /* 10-bit: the value, at 10 bits */
  {
    Ref<ID3D11Texture2D> dst;
    dst.p = make_target(c, DW, DH, DXGI_FORMAT_R10G10B10A2_UNORM);
    HRESULT hr = pfnBlt(c.ctx, dst, 0, nullptr, src, 0, nullptr, FILTER_POINT, IDENTITY);
    auto img = readback(c, dst);
    int bad = 0;

    for (UINT y : ys) {
      for (UINT x : xs) {
        uint32_t s = big_texel(map(x), map(y)), v = img[y * DW + x];

        for (int i = 0; i < 3; i++) {
          int expected = int(std::lround(((s >> (8 * i)) & 0xff) / 255.0 * 1023.0));
          bad += std::abs(int((v >> (10 * i)) & 0x3ff) - expected) > 1;
        }

        bad += (v >> 30) != 3;
      }
    }

    check(hr == S_OK && !bad, "present.1280x720_to_1920x1080_rgb10a2", "hr %#x %d channels wrong", unsigned(hr), bad);
  }

  /* each turn, onto the matching shape */
  static const struct {
    uint32_t rotation;
    const char* name;
    UINT w, h;
  } turns[] = {
    { ROTATE90,  "present.rotate90",  DH, DW },
    { ROTATE180, "present.rotate180", DW, DH },
    { ROTATE270, "present.rotate270", DH, DW },
  };

  for (const auto& t : turns) {
    Ref<ID3D11Texture2D> dst;
    dst.p = make_target(c, t.w, t.h, DXGI_FORMAT_R8G8B8A8_UNORM);
    HRESULT hr = pfnBlt(c.ctx, dst, 0, nullptr, src, 0, nullptr, FILTER_POINT, t.rotation);
    auto img = readback(c, dst);
    int bad = 0;

    for (UINT y = 0; y < t.h; y++) {
      for (UINT x = 0; x < t.w; x++) {
        /* the unturned destination texel this one shows */
        UINT ux, uy;

        switch (t.rotation) {
          case ROTATE90:  ux = t.h - 1 - y; uy = x;           break;
          case ROTATE180: ux = t.w - 1 - x; uy = t.h - 1 - y; break;
          default:        ux = y;           uy = t.w - 1 - x; break;
        }

        bad += !shows(img[y * t.w + x], ux, uy, big_texel);
      }
    }

    check(hr == S_OK && !bad, t.name, "hr %#x %d texels wrong, top left %#x", unsigned(hr), bad, img[0]);
  }
}

static void test_state_kept(Ctx& c, ID3D11Texture2D* src) {
  Ref<ID3D11Texture2D> rt, dst;
  rt.p = make_target(c, 8, 8, DXGI_FORMAT_R8G8B8A8_UNORM);
  dst.p = make_target(c, 8, 8, DXGI_FORMAT_R8G8B8A8_UNORM);

  Ref<ID3D11RenderTargetView> rtv;
  Ref<ID3D11ShaderResourceView> srv;
  c.device->CreateRenderTargetView(rt, nullptr, &rtv);
  c.device->CreateShaderResourceView(src, nullptr, &srv);

  ID3D11RenderTargetView* rtvs[1] = { rtv };
  ID3D11ShaderResourceView* srvs[1] = { srv };
  D3D11_VIEWPORT vp = { 1.0f, 2.0f, 3.0f, 4.0f, 0.0f, 1.0f };
  c.ctx->OMSetRenderTargets(1, rtvs, nullptr);
  c.ctx->PSSetShaderResources(0, 1, srvs);
  c.ctx->RSSetViewports(1, &vp);

  HRESULT hr = pfnBlt(c.ctx, dst, 0, nullptr, src, 0, nullptr, FILTER_LINEAR, ROTATE90);

  ID3D11RenderTargetView* gotRtv = nullptr;
  ID3D11ShaderResourceView* gotSrv = nullptr;
  D3D11_VIEWPORT gotVp = { };
  UINT vpCount = 1;
  c.ctx->OMGetRenderTargets(1, &gotRtv, nullptr);
  c.ctx->PSGetShaderResources(0, 1, &gotSrv);
  c.ctx->RSGetViewports(&vpCount, &gotVp);

  check(hr == S_OK && gotRtv == rtv && gotSrv == srv && vpCount == 1 && !memcmp(&gotVp, &vp, sizeof(vp)),
    "state.kept");

  if (gotRtv) gotRtv->Release();
  if (gotSrv) gotSrv->Release();

  /* the render target still takes a clear */
  const float red[4] = { 1, 0, 0, 1 };
  c.ctx->ClearRenderTargetView(rtv, red);
  auto img = readback(c, rt);
  check(img[0] == rgba(255, 0, 0, 255), "state.rt_usable", "%#x", img[0]);

  c.ctx->ClearState();
}

static void test_refusals(Ctx& c, ID3D11Texture2D* src) {
  Ref<ID3D11Texture2D> dst, ui, srOnly;
  dst.p = make_target(c, 8, 8, DXGI_FORMAT_R8G8B8A8_UNORM);

  /* a colour which every refusal below must leave as it is */
  {
    Ref<ID3D11RenderTargetView> rtv;
    const float magenta[4] = { 1.0f, 0.0f, 1.0f, 1.0f };
    c.device->CreateRenderTargetView(dst, nullptr, &rtv);
    c.ctx->ClearRenderTargetView(rtv, magenta);
  }

  const blt_rect outside = { 0, 0, 9, 8 };
  const blt_rect empty = { 2, 2, 2, 4 };
  const blt_rect negative = { -1, 0, 2, 2 };
  check(pfnBlt(c.ctx, dst, 0, &outside, src, 0, nullptr, FILTER_POINT, IDENTITY) == E_INVALIDARG, "refuse.rect_outside");
  check(pfnBlt(c.ctx, dst, 0, &empty, src, 0, nullptr, FILTER_POINT, IDENTITY) == E_INVALIDARG, "refuse.rect_empty");
  check(pfnBlt(c.ctx, dst, 0, nullptr, src, 0, &negative, FILTER_POINT, IDENTITY) == E_INVALIDARG, "refuse.src_rect_negative");
  check(pfnBlt(c.ctx, dst, 0, nullptr, src, 0, nullptr, 2, IDENTITY) == E_INVALIDARG, "refuse.filter");
  check(pfnBlt(c.ctx, dst, 0, nullptr, src, 0, nullptr, FILTER_POINT, 5) == E_INVALIDARG, "refuse.rotation");
  check(pfnBlt(c.ctx, dst, 1, nullptr, src, 0, nullptr, FILTER_POINT, IDENTITY) == E_INVALIDARG, "refuse.subresource");
  check(pfnBlt(c.ctx, dst, 0, nullptr, dst, 0, nullptr, FILTER_POINT, IDENTITY) == E_INVALIDARG, "refuse.same_subresource");
  check(pfnBlt(c.ctx, dst, 0, nullptr, nullptr, 0, nullptr, FILTER_POINT, IDENTITY) == E_INVALIDARG, "refuse.null_source");

  ui.p = make_texture(c, 8, 8, DXGI_FORMAT_R8G8B8A8_UINT, D3D11_BIND_RENDER_TARGET);
  check(pfnBlt(c.ctx, ui, 0, nullptr, src, 0, nullptr, FILTER_POINT, IDENTITY) == E_INVALIDARG, "refuse.integer_destination");

  srOnly.p = make_texture(c, 8, 8, DXGI_FORMAT_R8G8B8A8_UNORM, D3D11_BIND_SHADER_RESOURCE);
  check(pfnBlt(c.ctx, srOnly, 0, nullptr, src, 0, nullptr, FILTER_POINT, IDENTITY) == E_INVALIDARG, "refuse.destination_not_rt");

  Ref<ID3D11Texture2D> rtOnly;
  rtOnly.p = make_texture(c, 8, 8, DXGI_FORMAT_R8G8B8A8_UNORM, D3D11_BIND_RENDER_TARGET);
  check(pfnBlt(c.ctx, dst, 0, nullptr, rtOnly, 0, nullptr, FILTER_POINT, IDENTITY) == E_INVALIDARG, "refuse.source_not_sampled");

  Ref<ID3D11DeviceContext> deferred;
  c.device->CreateDeferredContext(0, &deferred);
  check(pfnBlt(deferred, dst, 0, nullptr, src, 0, nullptr, FILTER_POINT, IDENTITY) == E_INVALIDARG, "refuse.deferred_context");

  Ctx other;

  if (create_device(other)) {
    Ref<ID3D11Texture2D> foreign;
    foreign.p = make_target(other, 8, 8, DXGI_FORMAT_R8G8B8A8_UNORM);
    check(pfnBlt(c.ctx, dst, 0, nullptr, foreign, 0, nullptr, FILTER_POINT, IDENTITY) == E_INVALIDARG, "refuse.foreign_source");
    check(pfnBlt(c.ctx, foreign, 0, nullptr, src, 0, nullptr, FILTER_POINT, IDENTITY) == E_INVALIDARG, "refuse.foreign_destination");
  } else {
    check(false, "refuse.foreign", "second device");
  }

  /* a multisampled source, refused for its destination rectangle after
   * everything else has been checked */
  Ref<ID3D11Texture2D> ms;
  ms.p = make_texture(c, 8, 8, DXGI_FORMAT_R8G8B8A8_UNORM, D3D11_BIND_RENDER_TARGET, 4);
  check(pfnBlt(c.ctx, dst, 0, &outside, ms, 0, nullptr, FILTER_LINEAR, IDENTITY) == E_INVALIDARG, "refuse.ms_rect_outside");

  auto img = readback(c, dst);
  int touched = 0;

  for (uint32_t texel : img)
    touched += texel != rgba(255, 0, 255, 255);

  check(img.size() == 64 && !touched, "refuse.records_nothing", "%d texels changed", touched);
}

/* An object of another library, reduced to what the export may ask of
 * it: QueryInterface answers no interface, and every other slot returns
 * 0, which GetType reads as D3D11_DEVICE_CONTEXT_IMMEDIATE, so that a
 * library which asks for its type first still comes to the question. */
static HRESULT STDMETHODCALLTYPE foreign_query_interface(void*, REFIID, void** ppv) {
  if (ppv)
    *ppv = nullptr;

  return E_NOINTERFACE;
}

static ULONG STDMETHODCALLTYPE foreign_ref(void*) {
  return 1;
}

static uintptr_t STDMETHODCALLTYPE foreign_stub(void*) {
  return 0;
}

static void test_foreign_context(Ctx& c, ID3D11Texture2D* src) {
  static void* vtable[256];

  for (auto& slot : vtable)
    slot = reinterpret_cast<void*>(&foreign_stub);

  vtable[0] = reinterpret_cast<void*>(&foreign_query_interface);
  vtable[1] = reinterpret_cast<void*>(&foreign_ref);
  vtable[2] = reinterpret_cast<void*>(&foreign_ref);

  struct { void** vtbl; } foreign = { vtable };

  Ref<ID3D11Texture2D> dst;
  dst.p = make_target(c, 8, 8, DXGI_FORMAT_R8G8B8A8_UNORM);

  HRESULT hr = pfnBlt(&foreign, dst, 0, nullptr, src, 0, nullptr, FILTER_POINT, IDENTITY);
  check(hr == E_INVALIDARG, "refuse.foreign_context", "hr %#x", unsigned(hr));
}

/* One image through two interfaces: a second texture over the first
 * one's VkImage.  Last, since a library which takes the call blits a
 * subresource onto itself. */
static void test_same_image(Ctx& c) {
  Ref<ID3D11Texture2D> tex, alias, other;
  Ref<IDXGIVkInteropSurface> surface;
  Ref<IDXGIVkInteropDevice1> interop;
  void* image = nullptr;

  tex.p = make_target(c, 8, 8, DXGI_FORMAT_R8G8B8A8_UNORM);

  D3D11_TEXTURE2D_DESC1 desc = { };
  tex->GetDesc(reinterpret_cast<D3D11_TEXTURE2D_DESC*>(&desc));

  if (FAILED(tex->QueryInterface(__uuidof(IDXGIVkInteropSurface), reinterpret_cast<void**>(&surface)))
   || FAILED(surface->GetVulkanImageInfo(&image, nullptr, nullptr))
   || FAILED(c.device->QueryInterface(__uuidof(IDXGIVkInteropDevice1), reinterpret_cast<void**>(&interop)))
   || FAILED(interop->CreateTexture2DFromVkImage(&desc, image, &alias)) || !alias) {
    check(false, "refuse.same_image_two_interfaces", "no alias texture");
    return;
  }

  /* the alias is a texture Blt takes, so a refusal is for the image */
  other.p = make_target(c, 8, 8, DXGI_FORMAT_R8G8B8A8_UNORM);
  HRESULT hr = pfnBlt(c.ctx, other, 0, nullptr, alias, 0, nullptr, FILTER_POINT, IDENTITY);
  check(hr == S_OK, "same_image.alias_taken", "hr %#x", unsigned(hr));

  HRESULT hrA = pfnBlt(c.ctx, tex, 0, nullptr, alias, 0, nullptr, FILTER_POINT, IDENTITY);
  HRESULT hrB = pfnBlt(c.ctx, alias, 0, nullptr, tex, 0, nullptr, FILTER_LINEAR, IDENTITY);
  check(hrA == E_INVALIDARG && hrB == E_INVALIDARG, "refuse.same_image_two_interfaces",
    "hr %#x %#x", unsigned(hrA), unsigned(hrB));
}

int main(int argc, char** argv) {
  const char* path = argc > 1 ? argv[1] : "libdxvk_d3d11.so.0";
  void* lib = dlopen(path, RTLD_NOW | RTLD_LOCAL);

  if (!lib) {
    printf("FAIL load %s: %s\n", path, dlerror());
    return 1;
  }

  pfnCreateDevice = reinterpret_cast<PFN_D3D11_CREATE_DEVICE>(dlsym(lib, "D3D11CreateDevice"));
  pfnBlt = reinterpret_cast<PFN_context_blt>(dlsym(lib, "dxvk_d3d11_context_blt"));

  check(pfnBlt != nullptr, "export.dxvk_d3d11_context_blt");

  if (!pfnCreateDevice || !pfnBlt) {
    printf("RESULT %d/%d failed\n", g_failures, g_checks);
    return g_failures;
  }

  Ctx c;

  if (!create_device(c)) {
    printf("FAIL device\n");
    return 1;
  }

  uint32_t small[4 * 2];

  for (UINT y = 0; y < 2; y++) {
    for (UINT x = 0; x < 4; x++)
      small[y * 4 + x] = small_texel(x, y);
  }

  Ref<ID3D11Texture2D> src;
  src.p = make_texture(c, 4, 2, DXGI_FORMAT_R8G8B8A8_UNORM, D3D11_BIND_SHADER_RESOURCE, 1, 1, small, 16);

  test_placement(c, src);
  test_turns(c, src);
  test_convert_rect(c, src);
  test_linear(c, src);
  test_multisampled(c, src);
  test_typeless(c);
  test_present_sizes(c);
  test_state_kept(c, src);
  test_refusals(c, src);
  test_foreign_context(c, src);
  test_same_image(c);

  printf("RESULT %d/%d failed\n", g_failures, g_checks);
  return g_failures;
}
