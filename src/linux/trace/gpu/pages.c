// Keep the small-scene storage path. For a big table the same packed
// words cross the WebGPU API as integer texels. A single row address
// works on the portable 8192 x 8192 limit, with no optional GPU features.
#include "packet.h"

static void clear(Table *t) {
  bs_release(&t->buffer);
  if (t->view) wgpuTextureViewRelease(t->view);
  if (t->texture) wgpuTextureRelease(t->texture);
  *t=(Table){0};
}
bool pt_reserve(Compute *g,Table *t,bool paged,size_t bytes) {
  if (t->capacity>=bytes && paged==(t->view!=NULL)) return true;
  clear(t);
  if (!paged) {
    if (!bs_reserve(g,&t->buffer,bytes,WGPUBufferUsage_Storage|WGPUBufferUsage_CopyDst)) return false;
    t->capacity=t->buffer.size;
    return true;
  }
  unsigned rows=(bytes+16*PageWidth-1)/(16*PageWidth);
  WGPUTextureDescriptor desc=WGPU_TEXTURE_DESCRIPTOR_INIT;
  desc.dimension=WGPUTextureDimension_2D;
  desc.size=(WGPUExtent3D){PageWidth,rows,1};
  desc.format=WGPUTextureFormat_RGBA32Uint;
  desc.usage=WGPUTextureUsage_TextureBinding|WGPUTextureUsage_CopyDst;
  bs_push(g);
  t->texture=wgpuDeviceCreateTexture(g->device,&desc);
  if (t->texture) t->view=wgpuTextureCreateView(t->texture,NULL);
  if (!bs_pop(g) || !t->view) { clear(t); return false; }
  t->capacity=16ull*PageWidth*rows;
  return true;
}
void pt_write(Compute *g,Table *t,size_t offset,const void *data,size_t bytes) {
  WGPUTexelCopyTextureInfo target=WGPU_TEXEL_COPY_TEXTURE_INFO_INIT;
  target.texture=t->texture;
  WGPUTexelCopyBufferLayout layout=WGPU_TEXEL_COPY_BUFFER_LAYOUT_INIT;
  layout.bytesPerRow=16*PageWidth;
  const char *src=data;
  while (bytes) {
    size_t n=bytes<(32u<<20) ? bytes : 32u<<20;
    if (t->view) {
      // TLAS and dynamic poses can begin mid-row on subsequent exposures.
      // Keep them out of the persistent prefix, including a partial last row.
      unsigned i=offset/16,x=i%PageWidth,w=PageWidth-x,h=1;
      if (w>n/16) w=n/16;
      if (w==PageWidth) h=n/16/w;
      n=16ull*w*h;
      target.origin=(WGPUOrigin3D){x,i/PageWidth,0};
      wgpuQueueWriteTexture(g->queue,&target,src,n,&layout,&(WGPUExtent3D){w,h,1});
    } else wgpuQueueWriteBuffer(g->queue,t->buffer.handle,offset,src,n);
    t->written+=n;
    src+=n;
    offset+=n;
    bytes-=n;
    // Queue writes otherwise keep a second full copy live until the first
    // trace command. Drain only large transfers, not the per-frame TLAS.
    if (n>=(16u<<20)) {
      wgpuQueueSubmit(g->queue,0,NULL);
      wgpuDevicePoll(g->device,true,NULL);
    }
  }
}
