/*
 * Native shared-texture import: the description and size in a
 * dxn_shared_texture come from whoever hands it to OpenSharedResource, and
 * dxvk holds them to what the dmabuf and D3D11 allow.
 *
 * Build against a native build directory, e.g. build-r6:
 *   g++ -std=c++17 -O1 -o shared_import_test tests/native/shared_import_test.cpp \
 *     -Iinclude/native/windows -Iinclude/native/directx \
 *     -Isubprojects/directx-native/include -ldl
 * Run:
 *   DXVK_WSI_DRIVER=Headless LD_LIBRARY_PATH=build-r6/src/dxgi \
 *     ./shared_import_test build-r6/src/d3d11/libdxvk_d3d11.so
 *
 * A 64x64 shared texture's own descriptor opens.  The same descriptor
 * naming a zero width, a zero array size, a zero mip count (all levels) or
 * STAGING usage is refused, and so is one naming a 4096x4096 texture,
 * whether it also claims the size that needs or no size at all: the
 * dmabuf behind it holds 64x64.  A swap chain on the headless WSI fails to
 * create.  Every check prints a PASS or FAIL line; the exit status is the
 * number of failures.
 */

#include <cstdio>
#include <cstring>

#include <dlfcn.h>

#include <d3d11_4.h>
#include <dxgi1_2.h>

#include <directx-native/dxn_shared.h>

static int g_failures = 0;

static void check(bool ok, const char* name) {
  if (!ok)
    g_failures++;
  printf("%s %s\n", ok ? "PASS" : "FAIL", name);
  fflush(stdout);
}

template<typename T>
struct Ref {
  T* p = nullptr;
  ~Ref() { if (p) p->Release(); }
  T** operator & () { return &p; }
  T* operator -> () const { return p; }
  operator T* () const { return p; }
};

static HRESULT open_as(ID3D11Device* dev, const dxn_shared_texture& d) {
  ID3D11Texture2D* tex = nullptr;
  HRESULT hr = dev->OpenSharedResource(
    reinterpret_cast<HANDLE>(const_cast<dxn_shared_texture*>(&d)),
    __uuidof(ID3D11Texture2D), reinterpret_cast<void**>(&tex));
  if (tex)
    tex->Release();
  return hr;
}

int main(int argc, char** argv) {
  const char* path = argc > 1 ? argv[1] : "libdxvk_d3d11.so.0";
  void* lib = dlopen(path, RTLD_NOW | RTLD_LOCAL);
  if (!lib) {
    printf("FAIL dlopen %s: %s\n", path, dlerror());
    return 1;
  }
  auto create = reinterpret_cast<PFN_D3D11_CREATE_DEVICE>(dlsym(lib, "D3D11CreateDevice"));
  if (!create) {
    printf("FAIL no D3D11CreateDevice\n");
    return 1;
  }

  Ref<ID3D11Device> dev;
  Ref<ID3D11DeviceContext> ctx;
  D3D_FEATURE_LEVEL fl = D3D_FEATURE_LEVEL_11_0;
  if (FAILED(create(nullptr, D3D_DRIVER_TYPE_HARDWARE, nullptr, 0, &fl, 1,
                    D3D11_SDK_VERSION, &dev, nullptr, &ctx))) {
    printf("FAIL D3D11CreateDevice\n");
    return 1;
  }

  D3D11_TEXTURE2D_DESC td = { };
  td.Width = 64;
  td.Height = 64;
  td.MipLevels = 1;
  td.ArraySize = 1;
  td.Format = DXGI_FORMAT_R8G8B8A8_UNORM;
  td.SampleDesc.Count = 1;
  td.Usage = D3D11_USAGE_DEFAULT;
  td.BindFlags = D3D11_BIND_SHADER_RESOURCE | D3D11_BIND_RENDER_TARGET;
  td.MiscFlags = D3D11_RESOURCE_MISC_SHARED;
  Ref<ID3D11Texture2D> tex;
  Ref<IDXGIResource> res;
  HANDLE handle = nullptr;
  if (FAILED(dev->CreateTexture2D(&td, nullptr, &tex))
   || FAILED(tex->QueryInterface(__uuidof(IDXGIResource), reinterpret_cast<void**>(&res)))
   || FAILED(res->GetSharedHandle(&handle)) || !handle) {
    printf("FAIL shared texture export\n");
    return 1;
  }
  const dxn_shared_texture own = *reinterpret_cast<const dxn_shared_texture*>(handle);

  check(SUCCEEDED(open_as(dev, own)), "the texture's own descriptor opens");

  dxn_shared_texture d = own;
  d.meta.width = 0;
  check(open_as(dev, d) == E_INVALIDARG, "zero width refused");

  d = own;
  d.meta.array_size = 0;
  check(open_as(dev, d) == E_INVALIDARG, "zero array size refused");

  d = own;
  d.meta.mip_levels = 0;
  check(open_as(dev, d) == E_INVALIDARG, "zero mip count refused");

  d = own;
  d.meta.usage = D3D11_USAGE_STAGING;
  d.meta.bind_flags = 0;
  d.meta.cpu_access_flags = D3D11_CPU_ACCESS_READ;
  check(open_as(dev, d) == E_INVALIDARG, "STAGING usage refused");

  d = own;
  d.meta.width = 4096;
  d.meta.height = 4096;
  d.planes[0].pitch = 4096 * 4;
  d.size = 4096ull * 4096ull * 4ull;
  check(open_as(dev, d) == E_INVALIDARG,
        "a texture larger than the dmabuf, claiming its size, refused");

  d.size = 0;
  check(open_as(dev, d) == E_INVALIDARG,
        "a texture larger than the dmabuf, claiming no size, refused");

  Ref<IDXGIDevice> dxgiDevice;
  Ref<IDXGIAdapter> adapter;
  Ref<IDXGIFactory> factory;
  if (SUCCEEDED(dev->QueryInterface(__uuidof(IDXGIDevice), reinterpret_cast<void**>(&dxgiDevice)))
   && SUCCEEDED(dxgiDevice->GetAdapter(&adapter))
   && SUCCEEDED(adapter->GetParent(__uuidof(IDXGIFactory), reinterpret_cast<void**>(&factory)))) {
    DXGI_SWAP_CHAIN_DESC sd = { };
    sd.BufferDesc.Width = 64;
    sd.BufferDesc.Height = 64;
    sd.BufferDesc.Format = DXGI_FORMAT_R8G8B8A8_UNORM;
    sd.SampleDesc.Count = 1;
    sd.BufferUsage = DXGI_USAGE_RENDER_TARGET_OUTPUT;
    sd.BufferCount = 2;
    sd.OutputWindow = reinterpret_cast<HWND>(uintptr_t(0x1000));
    sd.Windowed = TRUE;
    sd.SwapEffect = DXGI_SWAP_EFFECT_FLIP_DISCARD;
    IDXGISwapChain* sc = nullptr;
    HRESULT hr = factory->CreateSwapChain(dev, &sd, &sc);
    if (sc)
      sc->Release();
    check(FAILED(hr), "a swap chain on the headless WSI fails to create");
  } else {
    check(false, "DXGI factory from the device");
  }

  printf("%d failure(s)\n", g_failures);
  return g_failures;
}
