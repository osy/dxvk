#include <algorithm>

#include "dxvk_device.h"
#include "dxvk_fence.h"

#ifndef _WIN32
#include <unistd.h>
#endif

namespace dxvk {

  DxvkFence::DxvkFence(
          DxvkDevice*           device,
    const DxvkFenceCreateInfo&  info)
  : m_vkd(device->vkd()), m_info(info),
    m_maxValueDifference(device->properties().vk12.maxTimelineSemaphoreValueDifference) {
    VkSemaphoreTypeCreateInfo typeInfo = { VK_STRUCTURE_TYPE_SEMAPHORE_TYPE_CREATE_INFO };
    typeInfo.semaphoreType = VK_SEMAPHORE_TYPE_TIMELINE;
    typeInfo.initialValue = info.initialValue;
    
    VkExportSemaphoreCreateInfo exportInfo = { VK_STRUCTURE_TYPE_EXPORT_SEMAPHORE_CREATE_INFO };
    exportInfo.handleTypes = info.sharedType;

    VkExternalSemaphoreFeatureFlags externalFeatures = 0;

    if (info.sharedType != VK_EXTERNAL_SEMAPHORE_HANDLE_TYPE_FLAG_BITS_MAX_ENUM) {
      auto vki = device->adapter()->vki();

      VkPhysicalDeviceExternalSemaphoreInfo externalInfo = { VK_STRUCTURE_TYPE_PHYSICAL_DEVICE_EXTERNAL_SEMAPHORE_INFO, &typeInfo };
      externalInfo.handleType = info.sharedType;

      VkExternalSemaphoreProperties externalProperties = { VK_STRUCTURE_TYPE_EXTERNAL_SEMAPHORE_PROPERTIES };
      vki->vkGetPhysicalDeviceExternalSemaphoreProperties(
        device->adapter()->handle(), &externalInfo, &externalProperties);

      externalFeatures = externalProperties.externalSemaphoreFeatures;

      if (externalFeatures & VK_EXTERNAL_SEMAPHORE_FEATURE_EXPORTABLE_BIT)
        typeInfo.pNext = &exportInfo;
      else
        Logger::warn(str::format("Exporting semaphores of type ", info.sharedType, " not supported by device"));
    }

    VkSemaphoreCreateInfo semaphoreInfo = { VK_STRUCTURE_TYPE_SEMAPHORE_CREATE_INFO, &typeInfo };

    VkResult vr = m_vkd->vkCreateSemaphore(m_vkd->device(),
      &semaphoreInfo, nullptr, &m_semaphore);

    if (vr != VK_SUCCESS)
      throw DxvkError("Failed to create timeline semaphore");

    if (info.sharedType == VK_EXTERNAL_SEMAPHORE_HANDLE_TYPE_OPAQUE_FD_BIT) {
      // Consumers of shared fences depend on the export/import being
      // real; fail loudly instead of degrading to a private fence.
#ifndef _WIN32
      // The fd entry points are those of VK_KHR_external_semaphore_fd,
      // which the device may not have enabled.
      if (!device->features().khrExternalSemaphoreFd) {
        m_vkd->vkDestroySemaphore(m_vkd->device(), m_semaphore, nullptr);
        throw DxvkError("Failed to share timeline semaphore: VK_KHR_external_semaphore_fd not enabled");
      }

      if (info.sharedFd < 0) {
        if (!(externalFeatures & VK_EXTERNAL_SEMAPHORE_FEATURE_EXPORTABLE_BIT)) {
          m_vkd->vkDestroySemaphore(m_vkd->device(), m_semaphore, nullptr);
          throw DxvkError("Failed to create shared timeline semaphore: opaque fd export not supported");
        }
      } else {
        if (!(externalFeatures & VK_EXTERNAL_SEMAPHORE_FEATURE_IMPORTABLE_BIT)) {
          m_vkd->vkDestroySemaphore(m_vkd->device(), m_semaphore, nullptr);
          throw DxvkError("Failed to import timeline semaphore: opaque fd import not supported");
        }

        // Vulkan consumes the fd on a successful import; the caller
        // keeps ownership of theirs, so import a dup. Opaque-fd
        // imports are permanent: the semaphore payload is shared, so
        // values signaled on one device are observed on all.
        int fd = dup(info.sharedFd);

        if (fd < 0) {
          m_vkd->vkDestroySemaphore(m_vkd->device(), m_semaphore, nullptr);
          throw DxvkError("Failed to import timeline semaphore: dup failed");
        }

        VkImportSemaphoreFdInfoKHR importInfo = { VK_STRUCTURE_TYPE_IMPORT_SEMAPHORE_FD_INFO_KHR };
        importInfo.semaphore = m_semaphore;
        importInfo.handleType = info.sharedType;
        importInfo.fd = fd;

        vr = m_vkd->vkImportSemaphoreFdKHR(m_vkd->device(), &importInfo);

        if (vr != VK_SUCCESS) {
          close(fd);
          m_vkd->vkDestroySemaphore(m_vkd->device(), m_semaphore, nullptr);
          throw DxvkError(str::format("Failed to import timeline semaphore: ", vr));
        }
      }
#endif
      return;
    }

    if (info.sharedHandle != INVALID_HANDLE_VALUE) {
      if (externalFeatures & VK_EXTERNAL_SEMAPHORE_FEATURE_IMPORTABLE_BIT) {
        VkImportSemaphoreWin32HandleInfoKHR importInfo = { VK_STRUCTURE_TYPE_IMPORT_SEMAPHORE_WIN32_HANDLE_INFO_KHR };
        importInfo.semaphore = m_semaphore;
        importInfo.handleType = info.sharedType;
        importInfo.handle = info.sharedHandle;

        vr = m_vkd->vkImportSemaphoreWin32HandleKHR(m_vkd->device(), &importInfo);
        if (vr != VK_SUCCESS)
          throw DxvkError("Failed to import timeline semaphore");
      } else {
        Logger::warn(str::format("Importing semaphores of type ", info.sharedType, " not supported by device"));
      }
    }

    if (info.sharedType != VK_EXTERNAL_SEMAPHORE_HANDLE_TYPE_FLAG_BITS_MAX_ENUM)
      initKmtHandles();
  }


  DxvkFence::~DxvkFence() {
    if (m_thread.joinable()) {
      {
        std::unique_lock<dxvk::mutex> lock(m_mutex);
        m_running = false;
        m_condVar.notify_one();
      }
      m_thread.join();
    }
    if (m_kmtLocal) {
      D3DKMT_DESTROYSYNCHRONIZATIONOBJECT desc = { };
      desc.hSyncObject = m_kmtLocal;
      D3DKMTDestroySynchronizationObject(&desc);
    }
    m_vkd->vkDestroySemaphore(m_vkd->device(), m_semaphore, nullptr);
  }


  void DxvkFence::enqueueWait(uint64_t value, DxvkFenceEvent&& event) {
    if (value > getValue()) {
      std::unique_lock<dxvk::mutex> lock(m_mutex);
      m_queue.emplace(value, std::move(event));

      if (!m_running) {
        m_running = true;
        m_thread = dxvk::thread([this] { run(); });
      } else {
        m_condVar.notify_one();
      }
      lock.unlock();
    } else {
      event();
    }
  }

  void DxvkFence::wait(uint64_t value) {
    VkSemaphoreWaitInfo waitInfo = { VK_STRUCTURE_TYPE_SEMAPHORE_WAIT_INFO };
    waitInfo.semaphoreCount = 1;
    waitInfo.pSemaphores = &m_semaphore;
    waitInfo.pValues = &value;
    VkResult vr = m_vkd->vkWaitSemaphores(
      m_vkd->device(), &waitInfo, ~0ull);

    if (vr != VK_SUCCESS) {
      Logger::err(str::format("Failed to wait for semaphore: ", vr));
    }
  }

  void DxvkFence::run() {
    uint64_t value = 0ull;

    VkSemaphoreWaitInfo waitInfo = { VK_STRUCTURE_TYPE_SEMAPHORE_WAIT_INFO };
    waitInfo.semaphoreCount = 1;
    waitInfo.pSemaphores = &m_semaphore;
    waitInfo.pValues = &value;

    while (true) {
      std::unique_lock<dxvk::mutex> lock(m_mutex);

      m_condVar.wait(lock, [&]() { return !m_queue.empty() || !m_running; });

      // Query actual semaphore value and start from there, so that
      // we can skip over large increments in the semaphore value
      VkResult vr = m_vkd->vkGetSemaphoreCounterValue(m_vkd->device(), m_semaphore, &value);

      if (vr != VK_SUCCESS) {
        Logger::err(str::format("Failed to query semaphore value: ", vr));
        return;
      }

      // Signal all enqueued events whose value is not greater than
      // the current semaphore value
      while (!m_queue.empty() && m_queue.top().value <= value) {
        m_queue.top().event();
        m_queue.pop();
      }

      if (!m_running)
        return;

      if (m_queue.empty())
        continue;

      lock.unlock();

      // Wait for the semaphore to be singaled again and update state.
      // The timeout is unfortunate, but we can't always know when a
      // signal operation has been recorded, and the alternative would
      // be to create a teardown semaphore and use WAIT_ANY, which may
      // be fall back to a busy-wait loop on some drivers.
      value += 1;

      vr = m_vkd->vkWaitSemaphores(
        m_vkd->device(), &waitInfo, 10'000'000ull);

      if (vr != VK_SUCCESS && vr != VK_TIMEOUT) {
        Logger::err(str::format("Failed to wait for semaphore: ", vr));
        return;
      }
    }
  }

  bool DxvkFence::signal(uint64_t value) {
    std::lock_guard<dxvk::mutex> lock(m_signalMutex);

    uint64_t current = getValue();

    if (value <= current)
      return true;

    // vkSignalSemaphore: above the current value (03258), below every
    // pending signal (03259), within the value difference (03260)
    pruneGpuSignals(current);

    uint64_t target = value;

    for (uint64_t pending : m_gpuSignals)
      target = std::min(target, pending - 1);

    if (target - current > m_maxValueDifference)
      target = current + m_maxValueDifference;

    if (target > current) {
      VkSemaphoreSignalInfo info = { VK_STRUCTURE_TYPE_SEMAPHORE_SIGNAL_INFO };
      info.semaphore = m_semaphore;
      info.value = target;

      VkResult vr = m_vkd->vkSignalSemaphore(m_vkd->device(), &info);

      if (vr != VK_SUCCESS)
        throw DxvkError(str::format("Failed to signal semaphore: ", vr));

      m_cpuRaised = std::max(m_cpuRaised, target);
    }

    return target == value;
  }


  bool DxvkFence::noteGpuSignal(uint64_t value) {
    std::lock_guard<dxvk::mutex> lock(m_signalMutex);

    if (value <= m_cpuRaised)
      return false;

    if (m_gpuSignals.size() >= 64)
      pruneGpuSignals(getValue());

    m_gpuSignals.push_back(value);
    return true;
  }


  void DxvkFence::pruneGpuSignals(uint64_t current) {
    m_gpuSignals.erase(std::remove_if(m_gpuSignals.begin(), m_gpuSignals.end(),
      [current] (uint64_t v) { return v <= current; }), m_gpuSignals.end());
  }


  uint64_t DxvkFence::getValue() {
    uint64_t value = 0;
    VkResult vr = m_vkd->vkGetSemaphoreCounterValue(m_vkd->device(), m_semaphore, &value);
    if (vr != VK_SUCCESS) {
      Logger::err(str::format("Failed to query semaphore value: ", vr));
    }
    return value;
  }

  int DxvkFence::sharedFd() const {
    if (m_info.sharedType != VK_EXTERNAL_SEMAPHORE_HANDLE_TYPE_OPAQUE_FD_BIT)
      return -1;

    VkSemaphoreGetFdInfoKHR fdInfo = { VK_STRUCTURE_TYPE_SEMAPHORE_GET_FD_INFO_KHR };
    fdInfo.semaphore = m_semaphore;
    fdInfo.handleType = m_info.sharedType;

    int fd = -1;
    VkResult vr = m_vkd->vkGetSemaphoreFdKHR(m_vkd->device(), &fdInfo, &fd);

    if (vr != VK_SUCCESS) {
      Logger::err(str::format("Failed to export semaphore fd: ", vr));
      return -1;
    }

    return fd;
  }


  HANDLE DxvkFence::sharedHandle() const {
    if (m_info.sharedType == VK_EXTERNAL_SEMAPHORE_HANDLE_TYPE_FLAG_BITS_MAX_ENUM)
      return INVALID_HANDLE_VALUE;

    VkSemaphoreGetWin32HandleInfoKHR win32HandleInfo = { VK_STRUCTURE_TYPE_SEMAPHORE_GET_WIN32_HANDLE_INFO_KHR };
    win32HandleInfo.semaphore = m_semaphore;
    win32HandleInfo.handleType = m_info.sharedType;

    HANDLE sharedHandle = INVALID_HANDLE_VALUE;
    VkResult vr = m_vkd->vkGetSemaphoreWin32HandleKHR(m_vkd->device(), &win32HandleInfo, &sharedHandle);

    if (vr != VK_SUCCESS)
      Logger::err(str::format("Failed to get semaphore handle: ", vr));

    return sharedHandle;
  }


  void DxvkFence::initKmtHandles() {
#ifdef _WIN32
    VkSemaphoreGetWin32HandleInfoKHR win32HandleInfo = { VK_STRUCTURE_TYPE_SEMAPHORE_GET_WIN32_HANDLE_INFO_KHR };
    win32HandleInfo.semaphore = m_semaphore;
    win32HandleInfo.handleType = m_info.sharedType;

    HANDLE sharedHandle = INVALID_HANDLE_VALUE;
    VkResult vr = m_vkd->vkGetSemaphoreWin32HandleKHR(m_vkd->device(), &win32HandleInfo, &sharedHandle);
    if (vr != VK_SUCCESS) {
      Logger::err(str::format("Failed to get semaphore handle: ", vr));
    } else if (m_info.sharedType == VK_EXTERNAL_SEMAPHORE_HANDLE_TYPE_OPAQUE_WIN32_KMT_BIT) {
      D3DKMT_OPENSYNCHRONIZATIONOBJECT desc = { };
      desc.hSharedHandle = HandleToULong(sharedHandle);

      if (D3DKMTOpenSynchronizationObject(&desc)) {
        Logger::warn("DxvkFence::DxvkFence: Failed to open shared D3DKMT handle");
      } else {
        m_kmtLocal = desc.hSyncObject;
        m_kmtGlobal = desc.hSharedHandle;
      }
    } else {
      D3DKMT_OPENSYNCOBJECTFROMNTHANDLE desc = { };
      desc.hNtHandle = sharedHandle;

      if (D3DKMTOpenSyncObjectFromNtHandle(&desc)) {
        Logger::warn("DxvkFence::DxvkFence: Failed to open shared NT handle");
      } else {
        m_kmtLocal = desc.hSyncObject;
      }
      CloseHandle(sharedHandle);
    }
#else
    Logger::warn("DxvkFence::initKmtHandles: Not implemented on this platform");
#endif
  }
}
