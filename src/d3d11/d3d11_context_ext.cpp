#include <vector>
#include <utility>
#include <cstring>

#include "d3d11_device.h"
#include "d3d11_context_imm.h"
#include "d3d11_context_def.h"
#include "d3d11_cuda.h"

#include "../util/log/log.h"

namespace dxvk {
  
  template<typename ContextType>
  D3D11DeviceContextExt<ContextType>::D3D11DeviceContextExt(
          ContextType*          pContext)
  : m_ctx(pContext) {
    
  }
  
  
  template<typename ContextType>
  ULONG STDMETHODCALLTYPE D3D11DeviceContextExt<ContextType>::AddRef() {
    return m_ctx->AddRef();
  }
  
  
  template<typename ContextType>
  ULONG STDMETHODCALLTYPE D3D11DeviceContextExt<ContextType>::Release() {
    return m_ctx->Release();
  }
  
  
  template<typename ContextType>
  HRESULT STDMETHODCALLTYPE D3D11DeviceContextExt<ContextType>::QueryInterface(
          REFIID                  riid,
          void**                  ppvObject) {
    return m_ctx->QueryInterface(riid, ppvObject);
  }
  
  
  template<typename ContextType>
  void STDMETHODCALLTYPE D3D11DeviceContextExt<ContextType>::MultiDrawIndirect(
          UINT                    DrawCount,
          ID3D11Buffer*           pBufferForArgs,
          UINT                    ByteOffsetForArgs,
          UINT                    ByteStrideForArgs) {
    D3D10DeviceLock lock = m_ctx->LockContext();
    m_ctx->SetDrawBuffers(pBufferForArgs, nullptr);
    
    if (unlikely(m_ctx->HasDirtyGraphicsBindings()))
      m_ctx->ApplyDirtyGraphicsBindings();

    m_ctx->EmitCs([
      cCount  = DrawCount,
      cOffset = ByteOffsetForArgs,
      cStride = ByteStrideForArgs
    ] (DxvkContext* ctx) {
      ctx->drawIndirect(cOffset, cCount, cStride, false);
    });
  }
  
  
  template<typename ContextType>
  void STDMETHODCALLTYPE D3D11DeviceContextExt<ContextType>::MultiDrawIndexedIndirect(
          UINT                    DrawCount,
          ID3D11Buffer*           pBufferForArgs,
          UINT                    ByteOffsetForArgs,
          UINT                    ByteStrideForArgs) {
    D3D10DeviceLock lock = m_ctx->LockContext();
    m_ctx->SetDrawBuffers(pBufferForArgs, nullptr);

    if (unlikely(m_ctx->HasDirtyGraphicsBindings()))
      m_ctx->ApplyDirtyGraphicsBindings();

    m_ctx->EmitCs([
      cCount  = DrawCount,
      cOffset = ByteOffsetForArgs,
      cStride = ByteStrideForArgs
    ] (DxvkContext* ctx) {
      ctx->drawIndexedIndirect(cOffset, cCount, cStride, false);
    });
  }
  
  
  template<typename ContextType>
  void STDMETHODCALLTYPE D3D11DeviceContextExt<ContextType>::MultiDrawIndirectCount(
          UINT                    MaxDrawCount,
          ID3D11Buffer*           pBufferForCount,
          UINT                    ByteOffsetForCount,
          ID3D11Buffer*           pBufferForArgs,
          UINT                    ByteOffsetForArgs,
          UINT                    ByteStrideForArgs) {
    D3D10DeviceLock lock = m_ctx->LockContext();
    m_ctx->SetDrawBuffers(pBufferForArgs, pBufferForCount);

    if (unlikely(m_ctx->HasDirtyGraphicsBindings()))
      m_ctx->ApplyDirtyGraphicsBindings();

    m_ctx->EmitCs([
      cMaxCount  = MaxDrawCount,
      cArgOffset = ByteOffsetForArgs,
      cCntOffset = ByteOffsetForCount,
      cStride    = ByteStrideForArgs
    ] (DxvkContext* ctx) {
      ctx->drawIndirectCount(cArgOffset, cCntOffset, cMaxCount, cStride);
    });
  }
  
  
  template<typename ContextType>
  void STDMETHODCALLTYPE D3D11DeviceContextExt<ContextType>::MultiDrawIndexedIndirectCount(
          UINT                    MaxDrawCount,
          ID3D11Buffer*           pBufferForCount,
          UINT                    ByteOffsetForCount,
          ID3D11Buffer*           pBufferForArgs,
          UINT                    ByteOffsetForArgs,
          UINT                    ByteStrideForArgs) {
    D3D10DeviceLock lock = m_ctx->LockContext();
    m_ctx->SetDrawBuffers(pBufferForArgs, pBufferForCount);

    if (unlikely(m_ctx->HasDirtyGraphicsBindings()))
      m_ctx->ApplyDirtyGraphicsBindings();

    m_ctx->EmitCs([
      cMaxCount  = MaxDrawCount,
      cArgOffset = ByteOffsetForArgs,
      cCntOffset = ByteOffsetForCount,
      cStride    = ByteStrideForArgs
    ] (DxvkContext* ctx) {
      ctx->drawIndexedIndirectCount(cArgOffset, cCntOffset, cMaxCount, cStride);
    });
  }
  
  
  template<typename ContextType>
  void STDMETHODCALLTYPE D3D11DeviceContextExt<ContextType>::SetDepthBoundsTest(
          BOOL                    Enable,
          FLOAT                   MinDepthBounds,
          FLOAT                   MaxDepthBounds) {
    D3D10DeviceLock lock = m_ctx->LockContext();

    DxvkDepthBounds db = { };
    db.minDepthBounds = Enable ? MinDepthBounds : 0.0f;
    db.maxDepthBounds = Enable ? MaxDepthBounds : 1.0f;
    
    m_ctx->EmitCs([cDepthBounds = db] (DxvkContext* ctx) {
      ctx->setDepthBounds(cDepthBounds);
    });
  }
  
  
  template<typename ContextType>
  void STDMETHODCALLTYPE D3D11DeviceContextExt<ContextType>::SetBarrierControl(
          UINT                    ControlFlags) {
    D3D10DeviceLock lock = m_ctx->LockContext();
    D3D11Device* parent = static_cast<D3D11Device*>(m_ctx->GetParentInterface());
    DxvkBarrierControlFlags flags = parent->GetOptionsBarrierControlFlags();

    if (ControlFlags & D3D11_VK_BARRIER_CONTROL_IGNORE_WRITE_AFTER_WRITE) {
      flags.set(DxvkBarrierControl::ComputeAllowReadWriteOverlap,
                DxvkBarrierControl::GraphicsAllowReadWriteOverlap);
    }

    m_ctx->EmitCs([cFlags = flags] (DxvkContext* ctx) {
      ctx->setBarrierControl(cFlags);
    });
  }


  template<typename ContextType>
  bool STDMETHODCALLTYPE D3D11DeviceContextExt<ContextType>::LaunchCubinShaderNVX(IUnknown* hShader, uint32_t GridX, uint32_t GridY, uint32_t GridZ,
      const void* pParams, uint32_t ParamSize, void* const* pReadResources, uint32_t NumReadResources, void* const* pWriteResources, uint32_t NumWriteResources) {
    D3D10DeviceLock lock = m_ctx->LockContext();

    CubinShaderWrapper* cubinShader = static_cast<CubinShaderWrapper*>(hShader);
    CubinShaderLaunchInfo launchInfo;

    const uint32_t maxResources = NumReadResources + NumWriteResources;
    launchInfo.buffers.reserve(maxResources);
    launchInfo.images.reserve(maxResources);

    for (uint32_t i = 0; i < NumReadResources; i++)
      launchInfo.insertResource(static_cast<ID3D11Resource*>(pReadResources[i]), DxvkAccess::Read);

    for (uint32_t i = 0; i < NumWriteResources; i++)
      launchInfo.insertResource(static_cast<ID3D11Resource*>(pWriteResources[i]), DxvkAccess::Write);

    launchInfo.paramSize = ParamSize;
    launchInfo.params.resize(launchInfo.paramSize);
    std::memcpy(launchInfo.params.data(), pParams, ParamSize);

    launchInfo.cuLaunchConfig[0] = reinterpret_cast<void*>(0x01); // CU_LAUNCH_PARAM_BUFFER_POINTER
    launchInfo.cuLaunchConfig[1] = launchInfo.params.data();
    launchInfo.cuLaunchConfig[2] = reinterpret_cast<void*>(0x02); // CU_LAUNCH_PARAM_BUFFER_SIZE
    launchInfo.cuLaunchConfig[3] = &launchInfo.paramSize; // yes, this actually requires a pointer to a size_t containing the parameter size
    launchInfo.cuLaunchConfig[4] = reinterpret_cast<void*>(0x00); // CU_LAUNCH_PARAM_END

    launchInfo.nvxLaunchInfo.function       = cubinShader->cuFunction();
    launchInfo.nvxLaunchInfo.gridDimX       = GridX;
    launchInfo.nvxLaunchInfo.gridDimY       = GridY;
    launchInfo.nvxLaunchInfo.gridDimZ       = GridZ;
    launchInfo.nvxLaunchInfo.blockDimX      = cubinShader->blockDim().width;
    launchInfo.nvxLaunchInfo.blockDimY      = cubinShader->blockDim().height;
    launchInfo.nvxLaunchInfo.blockDimZ      = cubinShader->blockDim().depth;
    launchInfo.nvxLaunchInfo.sharedMemBytes = 0;
    launchInfo.nvxLaunchInfo.paramCount     = 0;
    launchInfo.nvxLaunchInfo.pParams        = nullptr;
    launchInfo.nvxLaunchInfo.extraCount     = 1;
    launchInfo.nvxLaunchInfo.pExtras        = launchInfo.cuLaunchConfig.data();

    launchInfo.shader = cubinShader;

    /* Need to capture by value in case this gets called from a deferred context */
    m_ctx->AddCost(GpuCostEstimate::Dispatch);

    m_ctx->EmitCs([cLaunchInfo = std::move(launchInfo)] (DxvkContext* ctx) {
      ctx->launchCuKernelNVX(cLaunchInfo.nvxLaunchInfo, cLaunchInfo.buffers, cLaunchInfo.images);
    });

    // Track resource usage as necessary
    for (uint32_t i = 0; i < NumReadResources; i++)
      m_ctx->TrackResourceSequenceNumber(static_cast<ID3D11Resource*>(pReadResources[i]));

    for (uint32_t i = 0; i < NumWriteResources; i++)
      m_ctx->TrackResourceSequenceNumber(static_cast<ID3D11Resource*>(pWriteResources[i]));

    return true;
  }


  template<typename ContextType>
  HRESULT STDMETHODCALLTYPE D3D11DeviceContextExt<ContextType>::Blt(
          ID3D11Resource*         pDstResource,
          UINT                    DstSubresource,
    const RECT*                   pDstRect,
          ID3D11Resource*         pSrcResource,
          UINT                    SrcSubresource,
    const RECT*                   pSrcRect,
          D3D11_FILTER            Filter,
          DXGI_MODE_ROTATION      Rotation) {
    if constexpr (ContextType::IsDeferred) {
      return E_INVALIDARG;
    } else {
      if (!pDstResource || !pSrcResource)
        return E_INVALIDARG;

      if (Filter != D3D11_FILTER_MIN_MAG_MIP_POINT
       && Filter != D3D11_FILTER_MIN_MAG_MIP_LINEAR)
        return E_INVALIDARG;

      if (uint32_t(Rotation) > uint32_t(DXGI_MODE_ROTATION_ROTATE270))
        return E_INVALIDARG;

      // The caller vouches for neither pointer, and only a texture
      // of this device may be taken for one of our own types.
      Com<ID3D11Device> device;
      m_ctx->GetDevice(&device);

      for (ID3D11Resource* resource : { pDstResource, pSrcResource }) {
        Com<ID3D11Device> resourceDevice;
        resource->GetDevice(&resourceDevice);

        if (resourceDevice.ptr() != device.ptr())
          return E_INVALIDARG;

        D3D11_RESOURCE_DIMENSION type;
        resource->GetType(&type);

        if (type != D3D11_RESOURCE_DIMENSION_TEXTURE2D)
          return E_INVALIDARG;
      }

      // LockContext() locks only when the application turned on
      // multithread protection, which the caller cannot know about.
      // Take the same lock regardless: Blt then excludes other Blt
      // calls and every protected call. An unprotected application
      // takes no lock at all, so as with any method of the immediate
      // context, the caller must not call Blt while another thread
      // uses the context. The lock is recursive, so a thread already
      // holding it, e.g. through ID3D10Multithread::Enter, may call Blt.
      D3D10DeviceLock lock = m_ctx->GetMultithread().AcquireLockAlways();

      D3D11CommonTexture* dstTexture = GetCommonTexture(pDstResource);
      D3D11CommonTexture* srcTexture = GetCommonTexture(pSrcResource);

      Rc<DxvkImage> dstImage = dstTexture->GetImage();
      Rc<DxvkImage> srcImage = srcTexture->GetImage();

      if (!dstImage || !srcImage)
        return E_INVALIDARG;

      const D3D11_COMMON_TEXTURE_DESC* dstDesc = dstTexture->Desc();
      const D3D11_COMMON_TEXTURE_DESC* srcDesc = srcTexture->Desc();

      // The image, not the description: an option may create it single-sampled
      bool srcIsMultisampled = srcImage->info().sampleCount != VK_SAMPLE_COUNT_1_BIT;

      if (dstDesc->SampleDesc.Count != 1)
        return E_INVALIDARG;

      if (DstSubresource >= dstTexture->CountSubresources()
       || SrcSubresource >= srcTexture->CountSubresources())
        return E_INVALIDARG;

      // A depth-stencil texture is no colour, whatever its typeless
      // format would say. The destination is drawn to and the source
      // sampled, unless it is resolved first.
      if ((dstDesc->BindFlags | srcDesc->BindFlags) & D3D11_BIND_DEPTH_STENCIL)
        return E_INVALIDARG;

      DXGI_FORMAT dstFormat = GetBltColorFormat(dstDesc->Format);
      DXGI_FORMAT srcFormat = GetBltColorFormat(srcDesc->Format);

      if (!dstTexture->CheckViewCompatibility(D3D11_BIND_RENDER_TARGET, dstFormat, 0)
       || !srcTexture->CheckViewCompatibility(srcIsMultisampled ? 0u : UINT(D3D11_BIND_SHADER_RESOURCE), srcFormat, 0))
        return E_INVALIDARG;

      DXGI_VK_FORMAT_INFO dstFormatInfo = m_ctx->m_parent->LookupFormat(dstFormat, DXGI_VK_FORMAT_MODE_COLOR);
      DXGI_VK_FORMAT_INFO srcFormatInfo = m_ctx->m_parent->LookupFormat(srcFormat, DXGI_VK_FORMAT_MODE_COLOR);

      for (VkFormat format : { dstFormatInfo.Format, srcFormatInfo.Format }) {
        auto formatInfo = lookupFormatInfo(format);

        if (!formatInfo || formatInfo->aspectMask != VK_IMAGE_ASPECT_COLOR_BIT
         || formatInfo->flags.any(DxvkFormatFlag::BlockCompressed, DxvkFormatFlag::MultiPlane,
                                  DxvkFormatFlag::SampledUInt, DxvkFormatFlag::SampledSInt))
          return E_INVALIDARG;
      }

      // A colour attachment cannot swizzle what is written to it. Only
      // an alpha which the format does not store may be remapped.
      auto isChannel = [] (VkComponentSwizzle swizzle, VkComponentSwizzle channel) {
        return swizzle == VK_COMPONENT_SWIZZLE_IDENTITY || swizzle == channel;
      };

      if (!isChannel(dstFormatInfo.Swizzle.r, VK_COMPONENT_SWIZZLE_R)
       || !isChannel(dstFormatInfo.Swizzle.g, VK_COMPONENT_SWIZZLE_G)
       || !isChannel(dstFormatInfo.Swizzle.b, VK_COMPONENT_SWIZZLE_B))
        return E_INVALIDARG;

      VkImageSubresource dstSubresource = dstTexture->GetSubresourceFromIndex(VK_IMAGE_ASPECT_COLOR_BIT, DstSubresource);
      VkImageSubresource srcSubresource = srcTexture->GetSubresourceFromIndex(VK_IMAGE_ASPECT_COLOR_BIT, SrcSubresource);

      // One subresource cannot be both drawn to and sampled. Two
      // interfaces may stand for one image: the same texture, or two
      // textures over one VkImage, e.g. CreateTexture2DFromVkImage or
      // D3D11On12 wrapping it twice. Their subresource indices count
      // their own mip levels, so compare the level and the layer.
      // The handle is read off the CS thread, as the interop reads it:
      // a VkImage given out to be wrapped is pinned to its image, and
      // the CS thread only moves an image to a VkImage of its own, so
      // the one transient match is two back buffers of one swap chain
      // in the middle of their rotation. Separate imports of one
      // dmabuf, such as a shared texture opened twice, are separate
      // VkImages over the same memory, which this cannot see.
      bool sameImage = dstImage == srcImage
                    || dstImage->handle() == srcImage->handle();

      if (sameImage && dstSubresource.mipLevel == srcSubresource.mipLevel
                    && dstSubresource.arrayLayer == srcSubresource.arrayLayer)
        return E_INVALIDARG;

      VkExtent3D dstExtent = dstTexture->MipLevelExtent(dstSubresource.mipLevel);
      VkExtent3D srcExtent = srcTexture->MipLevelExtent(srcSubresource.mipLevel);

      RECT dstRect = pDstRect ? *pDstRect : RECT { 0, 0, LONG(dstExtent.width), LONG(dstExtent.height) };
      RECT srcRect = pSrcRect ? *pSrcRect : RECT { 0, 0, LONG(srcExtent.width), LONG(srcExtent.height) };

      auto isInside = [] (const RECT& rect, const VkExtent3D& extent) {
        return rect.left >= 0 && rect.top >= 0 && rect.left < rect.right && rect.top < rect.bottom
            && rect.right <= LONG(extent.width) && rect.bottom <= LONG(extent.height);
      };

      if (!isInside(dstRect, dstExtent) || !isInside(srcRect, srcExtent))
        return E_INVALIDARG;

      std::array<VkOffset3D, 2> dstOffsets = {{
        { int32_t(dstRect.left),  int32_t(dstRect.top),    0 },
        { int32_t(dstRect.right), int32_t(dstRect.bottom), 1 } }};

      std::array<VkOffset3D, 2> srcOffsets = {{
        { int32_t(srcRect.left),  int32_t(srcRect.top),    0 },
        { int32_t(srcRect.right), int32_t(srcRect.bottom), 1 } }};

      DxvkBlitRotation rotation = DxvkBlitRotation::Identity;

      switch (Rotation) {
        case DXGI_MODE_ROTATION_ROTATE90:  rotation = DxvkBlitRotation::Rotate90;  break;
        case DXGI_MODE_ROTATION_ROTATE180: rotation = DxvkBlitRotation::Rotate180; break;
        case DXGI_MODE_ROTATION_ROTATE270: rotation = DxvkBlitRotation::Rotate270; break;
        default: break;
      }

      DxvkImageViewKey dstViewKey;
      dstViewKey.viewType = VK_IMAGE_VIEW_TYPE_2D;
      dstViewKey.format = dstFormatInfo.Format;
      dstViewKey.usage = VK_IMAGE_USAGE_COLOR_ATTACHMENT_BIT;
      dstViewKey.aspects = VK_IMAGE_ASPECT_COLOR_BIT;
      dstViewKey.mipIndex = dstSubresource.mipLevel;
      dstViewKey.mipCount = 1u;
      dstViewKey.layerIndex = dstSubresource.arrayLayer;
      dstViewKey.layerCount = 1u;

      DxvkImageViewKey srcViewKey;
      srcViewKey.viewType = VK_IMAGE_VIEW_TYPE_2D;
      srcViewKey.format = srcFormatInfo.Format;
      srcViewKey.usage = VK_IMAGE_USAGE_SAMPLED_BIT;
      srcViewKey.aspects = VK_IMAGE_ASPECT_COLOR_BIT;
      srcViewKey.mipIndex = srcSubresource.mipLevel;
      srcViewKey.mipCount = 1u;
      srcViewKey.layerIndex = srcSubresource.arrayLayer;
      srcViewKey.layerCount = 1u;
      srcViewKey.packedSwizzle = DxvkImageViewKey::packSwizzle(srcFormatInfo.Swizzle);

      // Everything that can fail is created before anything is
      // recorded, so that a failure leaves no work behind.
      Rc<DxvkImage> resolvedImage;

      // A multisampled source is resolved into a single-sampled image
      // of its subresource first, so that either filter reads whole
      // texels from inside the source rectangle only.
      if (srcIsMultisampled) {
        DxvkImageCreateInfo resolveInfo;
        resolveInfo.type          = VK_IMAGE_TYPE_2D;
        resolveInfo.format        = srcFormatInfo.Format;
        resolveInfo.sampleCount   = VK_SAMPLE_COUNT_1_BIT;
        resolveInfo.extent        = srcExtent;
        resolveInfo.numLayers     = 1u;
        resolveInfo.mipLevels     = 1u;
        resolveInfo.usage         = VK_IMAGE_USAGE_SAMPLED_BIT
                                  | VK_IMAGE_USAGE_COLOR_ATTACHMENT_BIT
                                  | VK_IMAGE_USAGE_TRANSFER_SRC_BIT
                                  | VK_IMAGE_USAGE_TRANSFER_DST_BIT;
        resolveInfo.stages        = VK_PIPELINE_STAGE_FRAGMENT_SHADER_BIT
                                  | VK_PIPELINE_STAGE_COLOR_ATTACHMENT_OUTPUT_BIT
                                  | VK_PIPELINE_STAGE_TRANSFER_BIT;
        resolveInfo.access        = VK_ACCESS_SHADER_READ_BIT
                                  | VK_ACCESS_TRANSFER_READ_BIT
                                  | VK_ACCESS_TRANSFER_WRITE_BIT
                                  | VK_ACCESS_COLOR_ATTACHMENT_READ_BIT
                                  | VK_ACCESS_COLOR_ATTACHMENT_WRITE_BIT;
        resolveInfo.tiling        = VK_IMAGE_TILING_OPTIMAL;
        resolveInfo.layout        = VK_IMAGE_LAYOUT_SHADER_READ_ONLY_OPTIMAL;
        resolveInfo.debugName     = "Blt resolve";

        resolvedImage = m_ctx->m_device->createImage(
          resolveInfo, VK_MEMORY_PROPERTY_DEVICE_LOCAL_BIT);

        srcViewKey.mipIndex = 0u;
        srcViewKey.layerIndex = 0u;
      }

      Rc<DxvkImageView> dstView = dstImage->createView(dstViewKey);
      Rc<DxvkImageView> srcView = (resolvedImage ? resolvedImage : srcImage)->createView(srcViewKey);

      if (resolvedImage) {
        VkImageResolve region = { };
        region.srcSubresource = { VK_IMAGE_ASPECT_COLOR_BIT, srcSubresource.mipLevel, srcSubresource.arrayLayer, 1u };
        region.dstSubresource = { VK_IMAGE_ASPECT_COLOR_BIT, 0u, 0u, 1u };
        region.extent = srcExtent;

        m_ctx->EmitCs([
          cDstImage = resolvedImage,
          cSrcImage = srcImage,
          cRegion   = region,
          cFormat   = srcFormatInfo.Format
        ] (DxvkContext* ctx) {
          ctx->resolveImage(cDstImage, cSrcImage, cRegion, cFormat,
            VK_RESOLVE_MODE_AVERAGE_BIT, VK_RESOLVE_MODE_NONE);
        });
      }

      m_ctx->AddCost(GpuCostEstimate::Transfer);

      m_ctx->EmitCs([
        cDstView    = std::move(dstView),
        cSrcView    = std::move(srcView),
        cDstOffsets = dstOffsets,
        cSrcOffsets = srcOffsets,
        cFilter     = Filter == D3D11_FILTER_MIN_MAG_MIP_LINEAR ? VK_FILTER_LINEAR : VK_FILTER_NEAREST,
        cRotation   = rotation
      ] (DxvkContext* ctx) {
        ctx->blitImageView(
          cDstView, cDstOffsets.data(),
          cSrcView, cSrcOffsets.data(),
          cFilter, cRotation, true);
      });

      m_ctx->TrackResourceSequenceNumber(pDstResource);
      m_ctx->TrackResourceSequenceNumber(pSrcResource);

      return S_OK;
    }
  }


  template<typename ContextType>
  DXGI_FORMAT D3D11DeviceContextExt<ContextType>::GetBltColorFormat(
          DXGI_FORMAT             Format) {
    // Some typeless formats map to integer formats, which neither
    // filter nor convert, so view each typeless layout as a colour.
    switch (Format) {
      case DXGI_FORMAT_R32G32B32A32_TYPELESS: return DXGI_FORMAT_R32G32B32A32_FLOAT;
      case DXGI_FORMAT_R32G32B32_TYPELESS:    return DXGI_FORMAT_R32G32B32_FLOAT;
      case DXGI_FORMAT_R16G16B16A16_TYPELESS: return DXGI_FORMAT_R16G16B16A16_FLOAT;
      case DXGI_FORMAT_R32G32_TYPELESS:       return DXGI_FORMAT_R32G32_FLOAT;
      case DXGI_FORMAT_R10G10B10A2_TYPELESS:  return DXGI_FORMAT_R10G10B10A2_UNORM;
      case DXGI_FORMAT_R8G8B8A8_TYPELESS:     return DXGI_FORMAT_R8G8B8A8_UNORM;
      case DXGI_FORMAT_R16G16_TYPELESS:       return DXGI_FORMAT_R16G16_FLOAT;
      case DXGI_FORMAT_R32_TYPELESS:          return DXGI_FORMAT_R32_FLOAT;
      case DXGI_FORMAT_R8G8_TYPELESS:         return DXGI_FORMAT_R8G8_UNORM;
      case DXGI_FORMAT_R16_TYPELESS:          return DXGI_FORMAT_R16_FLOAT;
      case DXGI_FORMAT_R8_TYPELESS:           return DXGI_FORMAT_R8_UNORM;
      case DXGI_FORMAT_B8G8R8A8_TYPELESS:     return DXGI_FORMAT_B8G8R8A8_UNORM;
      case DXGI_FORMAT_B8G8R8X8_TYPELESS:     return DXGI_FORMAT_B8G8R8X8_UNORM;
      default:                                return Format;
    }
  }


  template class D3D11DeviceContextExt<D3D11DeferredContext>;
  template class D3D11DeviceContextExt<D3D11ImmediateContext>;

}
