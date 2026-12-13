#pragma once

#include <functional>
#include <queue>
#include <utility>
#include <vector>

#include "dxvk_include.h"
#include "dxvk_adapter.h"

#include "../util/thread.h"

namespace dxvk {

  class DxvkDevice;
  class DxvkFence;

  using DxvkFenceEvent = std::function<void ()>;

  /**
   * \brief Fence create info
   */
  struct DxvkFenceCreateInfo {
    uint64_t        initialValue;
    VkExternalSemaphoreHandleTypeFlagBits sharedType = VK_EXTERNAL_SEMAPHORE_HANDLE_TYPE_FLAG_BITS_MAX_ENUM;
    union {
      HANDLE          sharedHandle = INVALID_HANDLE_VALUE;
    };
    // Borrowed opaque fd to import when sharedType is
    // VK_EXTERNAL_SEMAPHORE_HANDLE_TYPE_OPAQUE_FD_BIT;
    // dxvk dup()s it for the actual import.
    int             sharedFd = -1;
  };

  /**
   * \brief Fence-value pair
   */
  struct DxvkFenceValuePair {
    DxvkFenceValuePair() { }
    DxvkFenceValuePair(Rc<DxvkFence>&& fence_, uint64_t value_)
    : fence(std::move(fence_)), value(value_) { }
    DxvkFenceValuePair(const Rc<DxvkFence>& fence_, uint64_t value_)
    : fence(fence_), value(value_) { }

    Rc<DxvkFence> fence;
    uint64_t value;
  };

  /**
   * \brief Fence
   *
   * Wrapper around Vulkan timeline semaphores that
   * can signal an event when the value changes.
   */
  class DxvkFence : public RcObject {

  public:

    DxvkFence(
            DxvkDevice*           device,
      const DxvkFenceCreateInfo&  info);

    ~DxvkFence();

    /**
     * \brief Semaphore handle
     */
    VkSemaphore handle() const {
      return m_semaphore;
    }
    
    /**
     * \brief D3DKMT sync object local handle
     * \returns The sync object D3DKMT local handle
     * \returns \c 0 if fence is not shared
     */
    D3DKMT_HANDLE kmtLocal() const {
      return m_kmtLocal;
    }

    /**
     * \brief D3DKMT sync object global handle
     * \returns The sync object D3DKMT global handle
     * \returns \c 0 if sync object is not shared or shared with NT handle
     */
    D3DKMT_HANDLE kmtGlobal() const {
      return m_kmtGlobal;
    }

    /**
     * \brief Retrieves current semaphore value
     * \returns Current semaphore value
     */
    uint64_t getValue();

    /**
     * \brief Raises the semaphore from the CPU
     *
     * Work waiting on the GPU for the value goes on. Raises are
     * serialized against each other and against GPU signals a
     * context queues (see \ref noteGpuSignal), and keep to what
     * vkSignalSemaphore allows: never at or below the current
     * value, never at or past a GPU signal still pending, and
     * at most maxTimelineSemaphoreValueDifference past the
     * current value. Within that the semaphore goes as far as
     * it can towards the value.
     * \param [in] value Value to raise the semaphore to
     * \returns \c true if the semaphore is at or above the value
     */
    bool signal(uint64_t value);

    /**
     * \brief Notes a GPU signal a context is about to queue
     *
     * Until it completes, a CPU raise stays below it. One at or
     * below a value the CPU raised the semaphore to would be an
     * invalid signal and must not be queued.
     * \param [in] value Value the GPU signal names
     * \returns \c false if the signal must be dropped
     */
    bool noteGpuSignal(uint64_t value);

    /**
     * \brief Enqueues semaphore wait
     *
     * Signals the given event when the
     * semaphore reaches the given value.
     * \param [in] value Enqueue value
     * \param [in] event Callback
     */
    void enqueueWait(uint64_t value, DxvkFenceEvent&& event);

    /**
     * \brief Create a new shared handle to timeline semaphore backing the fence
     * \returns The shared handle with the type given by DxvkFenceCreateInfo::sharedType
     */
    HANDLE sharedHandle() const;

    /**
     * \brief Exports the timeline semaphore as an opaque fd
     *
     * Valid for fences created with the OPAQUE_FD shared type.
     * The returned fd is owned by the caller.
     * \returns Opaque fd, or -1 on failure
     */
    int sharedFd() const;

    /*
     * \brief Waits for the given value
     *
     * Blocks the calling thread until
     * the fence reaches the given value.
     * \param [in] value Value to wait for
    */
    void wait(uint64_t value);

  private:

    struct QueueItem {
      QueueItem() { }
      QueueItem(uint64_t v, DxvkFenceEvent&& e)
      : value(v), event(std::move(e)) { }

      uint64_t        value;
      DxvkFenceEvent  event;

      bool operator == (const QueueItem& item) const { return value == item.value; }
      bool operator != (const QueueItem& item) const { return value != item.value; }
      bool operator <  (const QueueItem& item) const { return value <  item.value; }
      bool operator <= (const QueueItem& item) const { return value <= item.value; }
      bool operator >  (const QueueItem& item) const { return value >  item.value; }
      bool operator >= (const QueueItem& item) const { return value >= item.value; }
    };

    Rc<vk::DeviceFn>                m_vkd;
    DxvkFenceCreateInfo             m_info;
    VkSemaphore                     m_semaphore;
    D3DKMT_HANDLE                   m_kmtLocal = 0;
    D3DKMT_HANDLE                   m_kmtGlobal = 0;

    std::priority_queue<QueueItem>  m_queue;
    bool                            m_running    = false;

    dxvk::mutex                     m_signalMutex;
    std::vector<uint64_t>           m_gpuSignals;
    uint64_t                        m_cpuRaised  = 0;
    uint64_t                        m_maxValueDifference = 0;

    void pruneGpuSignals(uint64_t current);

    dxvk::mutex                     m_mutex;
    dxvk::condition_variable        m_condVar;
    dxvk::thread                    m_thread;

    void run();

    void initKmtHandles();

  };

}
