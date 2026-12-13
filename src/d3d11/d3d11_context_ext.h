#pragma once

#include "d3d11_interfaces.h"

namespace dxvk {
  
  class D3D11DeferredContext;
  class D3D11ImmediateContext;

  template<typename ContextType>
  class D3D11DeviceContextExt : public ID3D11VkExtContext1 {
    
  public:
    
    D3D11DeviceContextExt(
            ContextType*            pContext);
    
    ULONG STDMETHODCALLTYPE AddRef();
    
    ULONG STDMETHODCALLTYPE Release();
    
    HRESULT STDMETHODCALLTYPE QueryInterface(
            REFIID                  riid,
            void**                  ppvObject);
    
    void STDMETHODCALLTYPE MultiDrawIndirect(
            UINT                    DrawCount,
            ID3D11Buffer*           pBufferForArgs,
            UINT                    ByteOffsetForArgs,
            UINT                    ByteStrideForArgs);
    
    void STDMETHODCALLTYPE MultiDrawIndexedIndirect(
            UINT                    DrawCount,
            ID3D11Buffer*           pBufferForArgs,
            UINT                    ByteOffsetForArgs,
            UINT                    ByteStrideForArgs);
    
    void STDMETHODCALLTYPE MultiDrawIndirectCount(
            UINT                    MaxDrawCount,
            ID3D11Buffer*           pBufferForCount,
            UINT                    ByteOffsetForCount,
            ID3D11Buffer*           pBufferForArgs,
            UINT                    ByteOffsetForArgs,
            UINT                    ByteStrideForArgs);
    
    void STDMETHODCALLTYPE MultiDrawIndexedIndirectCount(
            UINT                    MaxDrawCount,
            ID3D11Buffer*           pBufferForCount,
            UINT                    ByteOffsetForCount,
            ID3D11Buffer*           pBufferForArgs,
            UINT                    ByteOffsetForArgs,
            UINT                    ByteStrideForArgs);
    
    void STDMETHODCALLTYPE SetDepthBoundsTest(
            BOOL                    Enable,
            FLOAT                   MinDepthBounds,
            FLOAT                   MaxDepthBounds);
    
    void STDMETHODCALLTYPE SetBarrierControl(
            UINT                    ControlFlags);

    bool STDMETHODCALLTYPE LaunchCubinShaderNVX(
            IUnknown*               hShader,
            uint32_t                GridX,
            uint32_t                GridY,
            uint32_t                GridZ,
            const void*             pParams,
            uint32_t                paramSize,
            void* const*            pReadResources,
            uint32_t                NumReadResources,
            void* const*            pWriteResources,
            uint32_t                NumWriteResources);

    /**
     * \brief Blits a rectangle of one texture onto another
     *
     * Scales, converts between formats and turns the picture, and
     * leaves the D3D11 state of the context as it is. Immediate
     * contexts only. Both resources are 2D colour textures of this
     * device, the destination single-sampled; a multisampled source
     * is resolved first. A null rectangle is the whole subresource.
     * One subresource of one image, or of one VkImage, is never both
     * destination and source. Two imports of one dmabuf are not
     * recognised as one image.
     *
     * Takes the context lock whether or not multithread protection
     * is on. Without protection the application takes no lock, so
     * the caller must not call this while another thread uses the
     * context, as for any other method of the immediate context.
     * \param [in] Filter \c D3D11_FILTER_MIN_MAG_MIP_POINT or
     *    \c D3D11_FILTER_MIN_MAG_MIP_LINEAR
     * \param [in] Rotation Counter-clockwise turn of the picture:
     *    with \c DXGI_MODE_ROTATION_ROTATE90, the top left corner of
     *    the source rectangle lands on the bottom left corner of the
     *    destination rectangle.
     * \returns \c E_INVALIDARG for anything else
     */
    HRESULT STDMETHODCALLTYPE Blt(
            ID3D11Resource*         pDstResource,
            UINT                    DstSubresource,
      const RECT*                   pDstRect,
            ID3D11Resource*         pSrcResource,
            UINT                    SrcSubresource,
      const RECT*                   pSrcRect,
            D3D11_FILTER            Filter,
            DXGI_MODE_ROTATION      Rotation);

  private:

    ContextType* m_ctx;

    static DXGI_FORMAT GetBltColorFormat(
            DXGI_FORMAT             Format);

  };

}
