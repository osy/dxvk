/*
 * dxvk_d3d11_fence_signal: the directx-native CPU signal of a D3D11 fence.
 *
 * Build against a native build directory, e.g. build-n1a:
 *   g++ -std=c++17 -O1 -o fence_signal_test tests/native/fence_signal_test.cpp \
 *     -Iinclude/native/windows -Iinclude/native/directx -ldl
 * Run:
 *   DXVK_WSI_DRIVER=Headless LD_LIBRARY_PATH=build-n1a/src/dxgi \
 *     ./fence_signal_test build-n1a/src/d3d11/libdxvk_d3d11.so
 *
 * A context Wait on a fence nothing on the GPU signals holds the work behind
 * it; the export raises the fence from the CPU and lets the work go, in
 * order and with its results.  Another fence's raise releases nothing, a
 * raise never lowers a fence, a raise ahead of the Wait lets it through, and
 * NULL is E_INVALIDARG.  A raise stops short of a GPU signal of the fence
 * still pending (S_FALSE: Vulkan forbids a CPU signal at or past one) and
 * goes on once it ran; a GPU signal below a raise is dropped; raises from
 * several threads at once leave the fence at the highest.  The library is opened at run time, so that a build
 * without the export fails as such.  Every check prints a PASS or FAIL line;
 * the exit status is the number of failures.
 */

#include <chrono>
#include <cstdarg>
#include <cstdio>
#include <cstring>
#include <atomic>
#include <thread>
#include <vector>

#include <dlfcn.h>

#include <d3d11_4.h>

typedef int32_t (*PFN_fence_signal)(void* fence, uint64_t value);

static PFN_D3D11_CREATE_DEVICE  pfnCreateDevice;
static PFN_fence_signal         pfnSignal;

static int g_failures = 0;
static int g_checks = 0;

static void check(bool ok, const char* name) {
  g_checks++;
  if (!ok)
    g_failures++;
  printf("%s %s\n", ok ? "PASS" : "FAIL", name);
}

template<typename T>
struct Ref {
  T* p = nullptr;
  ~Ref() { if (p) p->Release(); }
  T** operator & () { return &p; }
  T* operator -> () const { return p; }
  operator T* () const { return p; }
};

static uint64_t now_ms() {
  return std::chrono::duration_cast<std::chrono::milliseconds>(
    std::chrono::steady_clock::now().time_since_epoch()).count();
}

static bool reached(ID3D11Fence* f, uint64_t v, unsigned ms) {
  const uint64_t t0 = now_ms();
  while (f->GetCompletedValue() < v) {
    if (now_ms() - t0 > ms)
      return false;
    std::this_thread::sleep_for(std::chrono::milliseconds(1));
  }
  return true;
}

static uint32_t pixel(ID3D11DeviceContext* ctx, ID3D11Texture2D* staging) {
  D3D11_MAPPED_SUBRESOURCE m;
  if (FAILED(ctx->Map(staging, 0, D3D11_MAP_READ, 0, &m)))
    return 0xdeadbeefu;
  uint32_t px;
  memcpy(&px, m.pData, sizeof(px));
  ctx->Unmap(staging, 0);
  return px;
}

int main(int argc, char** argv) {
  const char* path = argc > 1 ? argv[1] : "libdxvk_d3d11.so.0";
  void* lib = dlopen(path, RTLD_NOW | RTLD_LOCAL);

  if (!lib) {
    printf("FAIL load %s: %s\n", path, dlerror());
    return 1;
  }

  pfnCreateDevice = reinterpret_cast<PFN_D3D11_CREATE_DEVICE>(dlsym(lib, "D3D11CreateDevice"));
  pfnSignal = reinterpret_cast<PFN_fence_signal>(dlsym(lib, "dxvk_d3d11_fence_signal"));

  check(pfnSignal != nullptr, "export.dxvk_d3d11_fence_signal");

  if (!pfnCreateDevice || !pfnSignal) {
    printf("RESULT %d/%d failed\n", g_failures, g_checks);
    return g_failures;
  }

  Ref<ID3D11Device> device;
  Ref<ID3D11DeviceContext> ctx;
  D3D_FEATURE_LEVEL fl = D3D_FEATURE_LEVEL_11_1;

  if (FAILED(pfnCreateDevice(nullptr, D3D_DRIVER_TYPE_HARDWARE, nullptr, 0,
      &fl, 1, D3D11_SDK_VERSION, &device, nullptr, &ctx))) {
    printf("FAIL device\n");
    return 1;
  }

  Ref<ID3D11Device5> device5;
  Ref<ID3D11DeviceContext4> ctx4;
  Ref<ID3D11Fence> order, other, done;

  if (FAILED(device->QueryInterface(__uuidof(ID3D11Device5), reinterpret_cast<void**>(&device5)))
   || FAILED(ctx->QueryInterface(__uuidof(ID3D11DeviceContext4), reinterpret_cast<void**>(&ctx4)))
   || FAILED(device5->CreateFence(0, D3D11_FENCE_FLAG_NONE, __uuidof(ID3D11Fence), reinterpret_cast<void**>(&order)))
   || FAILED(device5->CreateFence(0, D3D11_FENCE_FLAG_NONE, __uuidof(ID3D11Fence), reinterpret_cast<void**>(&other)))
   || FAILED(device5->CreateFence(0, D3D11_FENCE_FLAG_NONE, __uuidof(ID3D11Fence), reinterpret_cast<void**>(&done)))) {
    printf("FAIL fences\n");
    return 1;
  }

  D3D11_TEXTURE2D_DESC td = { };
  td.Width = td.Height = 4;
  td.MipLevels = td.ArraySize = 1;
  td.Format = DXGI_FORMAT_R8G8B8A8_UNORM;
  td.SampleDesc.Count = 1;
  td.Usage = D3D11_USAGE_DEFAULT;
  td.BindFlags = D3D11_BIND_RENDER_TARGET;

  Ref<ID3D11Texture2D> rt, staging;
  Ref<ID3D11RenderTargetView> rtv;
  device->CreateTexture2D(&td, nullptr, &rt);
  td.Usage = D3D11_USAGE_STAGING;
  td.BindFlags = 0;
  td.CPUAccessFlags = D3D11_CPU_ACCESS_READ;
  device->CreateTexture2D(&td, nullptr, &staging);
  device->CreateRenderTargetView(rt, nullptr, &rtv);

  if (!rt || !staging || !rtv) {
    printf("FAIL textures\n");
    return 1;
  }

  const float red[4] = { 1, 0, 0, 1 }, green[4] = { 0, 1, 0, 1 };
  ctx->ClearRenderTargetView(rtv, red);
  ctx->CopyResource(staging, rt);
  check(pixel(ctx, staging) == 0xff0000ffu, "before.red");

  // Held: nothing raises the fence for 300 ms
  ctx4->Wait(order, 1);
  ctx->ClearRenderTargetView(rtv, green);
  ctx->CopyResource(staging, rt);
  ctx4->Signal(done, 1);
  ctx->Flush();
  check(!reached(done, 1, 300), "wait.holds");
  check(order->GetCompletedValue() == 0, "wait.order_unraised");

  // Another fence's raise lets nothing go
  check(pfnSignal(other, 9) == S_OK, "other.raise");
  check(!reached(done, 1, 100), "other.releases_nothing");

  // The raise lets the work go, in order, with its results
  check(pfnSignal(order, 1) == S_OK, "raise");
  check(reached(done, 1, 5000), "raise.releases");
  check(order->GetCompletedValue() == 1, "raise.completed_value");
  check(pixel(ctx, staging) == 0xff00ff00u, "raise.green");

  // Never lowered
  check(pfnSignal(order, 5) == S_OK, "raise.five");
  check(pfnSignal(order, 3) == S_OK, "raise.three");
  check(order->GetCompletedValue() == 5, "never_lowered");

  // A raise ahead of the Wait lets it straight through
  ctx4->Wait(order, 5);
  ctx4->Signal(done, 2);
  ctx->Flush();
  check(reached(done, 2, 5000), "raised_ahead");

  check(pfnSignal(nullptr, 1) == E_INVALIDARG, "null");

  // A GPU signal of the fence held behind a Wait is pending: a raise stops
  // short of it, and goes on once it ran
  Ref<ID3D11Fence> gate, pend;
  device5->CreateFence(0, D3D11_FENCE_FLAG_NONE, __uuidof(ID3D11Fence), reinterpret_cast<void**>(&gate));
  device5->CreateFence(0, D3D11_FENCE_FLAG_NONE, __uuidof(ID3D11Fence), reinterpret_cast<void**>(&pend));
  ctx4->Wait(gate, 1);
  ctx4->Signal(pend, 10);
  ctx->Flush();
  check(!reached(pend, 10, 100), "pending.held");
  check(pfnSignal(pend, 20) == S_FALSE, "pending.raise_stops_short");
  check(pend->GetCompletedValue() == 9, "pending.raised_below_it");
  check(pfnSignal(gate, 1) == S_OK, "pending.gate");
  check(reached(pend, 10, 5000), "pending.gpu_signal_ran");
  check(pfnSignal(pend, 20) == S_OK && pend->GetCompletedValue() == 20, "pending.raise_after");

  // A GPU signal below a raise is dropped: the fence stays
  ctx4->Signal(pend, 15);
  ctx4->Signal(done, 3);
  ctx->Flush();
  check(reached(done, 3, 5000) && pend->GetCompletedValue() == 20, "lower_gpu_signal_dropped");

  // Raises from several threads at once leave the fence at the highest,
  // and none reads it below its own right after
  Ref<ID3D11Fence> race;
  device5->CreateFence(0, D3D11_FENCE_FLAG_NONE, __uuidof(ID3D11Fence), reinterpret_cast<void**>(&race));
  std::atomic<bool> below = { false };
  std::vector<std::thread> threads;
  for (unsigned t = 0; t < 4; t++) {
    threads.emplace_back([&, t] {
      for (uint64_t i = 1; i <= 5000; i++) {
        uint64_t v = i * 4 + (3 - t);
        if (pfnSignal(race, v) != S_OK || race->GetCompletedValue() < v)
          below = true;
      }
    });
  }
  for (auto& th : threads)
    th.join();
  check(!below && race->GetCompletedValue() == 5000 * 4 + 3, "concurrent_raises");

  printf("RESULT %d/%d failed\n", g_failures, g_checks);
  return g_failures;
}
