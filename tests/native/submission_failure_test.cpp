/*
 * Exercise the submission and completion workers with a one-shot Vulkan error.
 * From the source directory, with a native DXVK build in build/:
 *
 *   out=build/submission-failure-test && mkdir -p "$out"
 *   clang++ -std=c++17 -shared -fPIC -DSUBMISSION_FAULT_LOADER \
 *     -Iinclude/vulkan/include tests/native/submission_failure_test.cpp \
 *     -ldl -o "$out/libvulkan.so"
 *   clang++ -std=c++17 -fms-extensions -Iinclude/native/windows -Iinclude/native/directx \
 *     tests/native/submission_failure_test.cpp -ldl -pthread \
 *     -o "$out/submission_failure_test"
 *   DXVK_WSI_DRIVER=Headless LD_LIBRARY_PATH="$out:build/src/dxgi" \
 *     timeout -k 2s 15s "$out/submission_failure_test" \
 *     build/src/d3d11/libdxvk_d3d11.so "$out/libvulkan.so" submit
 *
 * Repeat with "wait" to inject the error during retirement. The fake
 * libvulkan.so forwards to the system loader and makes exactly one
 * vkQueueSubmit2 (or one vkWaitSemaphores on the dxvk-queue thread) return
 * VK_ERROR_OUT_OF_DEVICE_MEMORY. The test passes if the device reports
 * removal and further work, as well as releasing the device, returns.
 * Without a fix it hangs until the timeout kills it (exit status 124/137).
 */

#include <atomic>
#include <cstdio>
#include <cstring>

#include <dlfcn.h>

#ifdef SUBMISSION_FAULT_LOADER

#include <pthread.h>
#include <vulkan/vulkan.h>

namespace {
  std::atomic<int> fault = { 0 };
  std::atomic<unsigned> injected = { 0 };
  PFN_vkQueueSubmit2 realSubmit;
  PFN_vkWaitSemaphores realWait;

  bool inject(int kind) {
    if (!fault.compare_exchange_strong(kind, 0))
      return false;

    injected++;
    return true;
  }

  VKAPI_ATTR VkResult VKAPI_CALL submit(
    VkQueue queue, uint32_t count, const VkSubmitInfo2* infos, VkFence fence) {
    if (inject(1)) {
      std::fprintf(stderr, "Injected VK_ERROR_OUT_OF_DEVICE_MEMORY from vkQueueSubmit2\n");
      return VK_ERROR_OUT_OF_DEVICE_MEMORY;
    }

    return realSubmit(queue, count, infos, fence);
  }

  VKAPI_ATTR VkResult VKAPI_CALL wait(
    VkDevice device, const VkSemaphoreWaitInfo* info, uint64_t timeout) {
    char name[16] = { };

    if (!pthread_getname_np(pthread_self(), name, sizeof(name))
     && !std::strcmp(name, "dxvk-queue") && inject(2)) {
      std::fprintf(stderr, "Injected VK_ERROR_OUT_OF_DEVICE_MEMORY from vkWaitSemaphores\n");
      return VK_ERROR_OUT_OF_DEVICE_MEMORY;
    }

    return realWait(device, info, timeout);
  }

  void* realLoader() {
    static void* library = dlopen("libvulkan.so.1", RTLD_NOW | RTLD_LOCAL);
    return library;
  }

  VKAPI_ATTR PFN_vkVoidFunction VKAPI_CALL deviceProc(VkDevice device, const char* name) {
    static auto get = reinterpret_cast<PFN_vkGetDeviceProcAddr>(
      dlsym(realLoader(), "vkGetDeviceProcAddr"));

    auto proc = get(device, name);

    if (proc && !std::strcmp(name, "vkQueueSubmit2")) {
      realSubmit = reinterpret_cast<PFN_vkQueueSubmit2>(proc);
      return reinterpret_cast<PFN_vkVoidFunction>(submit);
    }

    if (proc && !std::strcmp(name, "vkWaitSemaphores")) {
      realWait = reinterpret_cast<PFN_vkWaitSemaphores>(proc);
      return reinterpret_cast<PFN_vkVoidFunction>(wait);
    }

    return proc;
  }
}

extern "C" VKAPI_ATTR PFN_vkVoidFunction VKAPI_CALL vkGetInstanceProcAddr(
  VkInstance instance, const char* name) {
  if (!std::strcmp(name, "vkGetDeviceProcAddr"))
    return reinterpret_cast<PFN_vkVoidFunction>(deviceProc);

  static auto get = reinterpret_cast<PFN_vkGetInstanceProcAddr>(
    dlsym(realLoader(), "vkGetInstanceProcAddr"));
  return get(instance, name);
}

extern "C" void arm_submission_fault(int kind) {
  fault.store(kind);
}

extern "C" unsigned injected_submission_faults() {
  return injected.load();
}

#else

#include <chrono>
#include <thread>

#include <d3d11_4.h>

template<typename T>
struct Ref {
  T* p = nullptr;
  ~Ref() { if (p) p->Release(); }
  T** operator & () { return &p; }
  T* operator -> () const { return p; }
  operator T* () const { return p; }
};

static bool run(PFN_D3D11_CREATE_DEVICE createDevice, void (*arm)(int),
                unsigned (*injected)(), int kind) {
  Ref<ID3D11Device> device;
  Ref<ID3D11DeviceContext> context;
  Ref<ID3D11Texture2D> texture, staging;
  Ref<ID3D11RenderTargetView> view;
  D3D_FEATURE_LEVEL level = D3D_FEATURE_LEVEL_11_1;

  if (FAILED(createDevice(nullptr, D3D_DRIVER_TYPE_HARDWARE, nullptr, 0,
                         &level, 1, D3D11_SDK_VERSION, &device, nullptr, &context)))
    return false;

  D3D11_TEXTURE2D_DESC desc = { };
  desc.Width = desc.Height = 64;
  desc.MipLevels = desc.ArraySize = desc.SampleDesc.Count = 1;
  desc.Format = DXGI_FORMAT_R8G8B8A8_UNORM;
  desc.BindFlags = D3D11_BIND_RENDER_TARGET;

  if (FAILED(device->CreateTexture2D(&desc, nullptr, &texture))
   || FAILED(device->CreateRenderTargetView(texture, nullptr, &view)))
    return false;

  desc.Usage = D3D11_USAGE_STAGING;
  desc.BindFlags = 0;
  desc.CPUAccessFlags = D3D11_CPU_ACCESS_READ;

  if (FAILED(device->CreateTexture2D(&desc, nullptr, &staging)))
    return false;

  const float red[] = { 1, 0, 0, 1 };
  context->ClearRenderTargetView(view, red);
  context->CopyResource(staging, texture);

  D3D11_MAPPED_SUBRESOURCE mapped = { };

  if (FAILED(context->Map(staging, 0, D3D11_MAP_READ, 0, &mapped)))
    return false;

  const unsigned char expected[] = { 255, 0, 0, 255 };
  bool correct = !std::memcmp(mapped.pData, expected, sizeof(expected));
  context->Unmap(staging, 0);

  if (!correct || device->GetDeviceRemovedReason() != S_OK)
    return false;

  arm(kind);
  const float green[] = { 0, 1, 0, 1 };
  context->ClearRenderTargetView(view, green);
  context->Flush();

  auto deadline = std::chrono::steady_clock::now() + std::chrono::seconds(3);

  while (device->GetDeviceRemovedReason() == S_OK
      && std::chrono::steady_clock::now() < deadline)
    std::this_thread::sleep_for(std::chrono::milliseconds(1));

  bool lost = device->GetDeviceRemovedReason() == DXGI_ERROR_DEVICE_RESET && injected() == 1;

  // Follow-up work and the implicit drain on Release must both return.
  context->ClearRenderTargetView(view, red);
  context->Flush();

  return lost;
}

int main(int argc, char** argv) {
  if (argc != 4 || (std::strcmp(argv[3], "submit") && std::strcmp(argv[3], "wait")))
    return 2;

  void* loader = dlopen(argv[2], RTLD_NOW | RTLD_LOCAL);
  void* dxvk = dlopen(argv[1], RTLD_NOW | RTLD_LOCAL);

  if (!loader || !dxvk) {
    const char* error = dlerror();
    std::fprintf(stderr, "Could not load test libraries: %s\n", error ? error : "unknown error");
    return 1;
  }

  auto createDevice = reinterpret_cast<PFN_D3D11_CREATE_DEVICE>(dlsym(dxvk, "D3D11CreateDevice"));
  auto arm = reinterpret_cast<void (*)(int)>(dlsym(loader, "arm_submission_fault"));
  auto injected = reinterpret_cast<unsigned (*)()>(dlsym(loader, "injected_submission_faults"));
  int kind = !std::strcmp(argv[3], "submit") ? 1 : 2;
  bool passed = createDevice && arm && injected && run(createDevice, arm, injected, kind);
  std::printf("%s Vulkan %s failure drains the D3D11 device\n", passed ? "PASS" : "FAIL", argv[3]);
  return !passed;
}

#endif
