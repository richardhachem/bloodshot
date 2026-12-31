// Depth-first nodes with escape links: a miss skips the entire subtree.
// A leaf references a count plus either IDs or triples of absolute vertex
// indices and the local triangle ID (the stable equal-t tie breaker).
#include "packet.h"
#include "../fuzz.h"
#include "../../../gpu/light_tree.h"
#include "lamp_pick.h"
#include "../reservoir.h"
#include "../probes.h"
#include "../mat_ext.h"
#include "../medium.h"
#include <stdio.h>
#ifdef _WIN32
#include "../../../win/compat.h"
#else
#include <pthread.h>
#endif

enum { ClothRows=12 };
static const uint32_t nap_bits=1u<<BS_MAT_EXT_FUZZ_WEIGHT|1u<<BS_MAT_EXT_FUZZ_ROUGHNESS|1u<<BS_MAT_EXT_FUZZ_COLOR;

// Reserve data[0..FuzzWords) for the 32x32x3 LTC sheen LUT so fuzz.wgsl.inc
// reads the bound table via indexAt() instead of a 12 KiB WGSL const array.
enum { FuzzWords=sizeof k_fuzz_ltc/sizeof k_fuzz_ltc[0] };
static_assert(FuzzWords==3072 && sizeof k_fuzz_ltc==FuzzWords*4 && FuzzWords%4==0);

typedef struct {
  Node *nodes;
  uint32_t *words;
  size_t base,offset,nn,nw;
  V eye;
} Stream;
// `rest` keeps only the draws that hardware ray queries leave out, and drops
// the subtrees where nothing remains.
static void emit(Stream *s,const Tree *tree,unsigned i,const Bank *bank,const Span *span,const World *rest) {
  size_t mark=s->nn;
  Node n=tree->nodes[i],*dst=s->nodes+s->nn++;
  *dst=n;
  if (n.count) {
    size_t head=s->nw++;
    dst->start=s->offset+head;
    uint32_t kept=0;
    for (size_t k=n.start;k<n.start+n.count;k++) {
      unsigned id=tree->order[k];
      if (rest && !rest->objects[id].rope) continue;
      kept++;
      if (span) {
        const uint32_t *ix=bank->indices+span->index+3*id;
        for (int j=0;j<3;j++)
          s->words[s->nw++]=span->start+ix[j];
      }
      s->words[s->nw++]=id;
    }
    s->words[head]=kept;
    if (!kept) { s->nw=head; s->nn=mark; return; }
  } else {
    dst->start=UINT32_MAX;
    // Bias the stackless order towards the primary rays. Camera-
    // independent BLASes stay resident. Change neither the candidate
    // sets nor the equal-distance tie keys in either hierarchy.
    unsigned r=0;
    if (!span) {
      Box a=node_box(tree->nodes[n.start]),b=node_box(tree->nodes[n.start+1]);
      V da=vmax(rgb(0),vmax(a.min-s->eye,s->eye-a.max));
      V db=vmax(rgb(0),vmax(b.min-s->eye,s->eye-b.max));
      r=dot(db,db)<dot(da,da);
    }
    emit(s,tree,n.start+r,bank,span,rest);
    emit(s,tree,n.start+1-r,bank,span,rest);
    if (s->nn==mark+1) { s->nn=mark; return; }
  }
  dst->count=s->base+s->nn;
}
static void append(Stream *s,const Tree *tree,const Bank *bank,const Span *span,const World *rest) {
  size_t first=s->nn;
  emit(s,tree,0,bank,span,rest);
  for (size_t j=first;j<s->nn;j++)
    if (s->nodes[j].count==s->base+s->nn) s->nodes[j].count=UINT32_MAX;
}
static size_t sat_add_sz(size_t a,uint64_t b) {
  return b>(uint64_t)(SIZE_MAX-a) ? SIZE_MAX : a+(size_t)b;
}
// Each binary SAH has (nodes + 1) / 2 leaves, each with one length word.
static void size_mesh(Layout *p,const Mesh *m) {
  p->nodes=sat_add_sz(p->nodes,m->tree.used);
  p->words=sat_add_sz(p->words,((uint64_t)m->tree.used+1ull)/2+(p->triangles ? 7ull : 4ull)*(m->span.length/3));
}
// A ray query reports a triangle by its position in the mesh, not in a leaf.
static void triples(Stream *s,const Bank *bank,const Span *span) {
  const uint32_t *ix=bank->indices+span->index;
  for (uint32_t k=0;k<span->length/3*3;k++)
    s->words[s->nw++]=span->start+ix[k];
}
static size_t aligned(size_t n) { return n>SIZE_MAX-3 ? SIZE_MAX : (n+3)&~(size_t)3; }
static _Thread_local char layout_err[256];
static uint64_t page_rows(uint64_t texels) {
  return texels ? (texels-1u)/(uint64_t)PageWidth+1u : 0u;
}
static uint64_t texels_mib_ceil(uint64_t texels) {
  // 1 MiB = 65536 uint4 (16-byte) texels.
  return texels ? (texels-1u)/65536u+1u : 0u;
}
static uint32_t table_max_rows(void) {
  uint32_t rows=bs_compute_max_texture_2d();
  if (rows<(uint32_t)MaxPages) rows=(uint32_t)MaxPages;
  // Keep every table within the 2 GiB total budget (16384 rows of 8192 uint4)
  // and well inside u32 WGSL texel/word addressing in pages.wgsl.inc.
  if (rows>2u*(uint32_t)MaxPages) rows=2u*(uint32_t)MaxPages;
  return rows;
}
static const char *table_overflow(const char *name,uint64_t texels,uint32_t max_rows) {
  uint64_t limit_texels=(uint64_t)PageWidth*max_rows;
  snprintf(layout_err,sizeof layout_err,
           "Scene3D %s table exceeds wgpu limit: needs %llu rows of %u uint4 texels "
           "(%llu texels, %llu MiB); limit is %u rows (%llu texels, %llu MiB)",
           name,(unsigned long long)page_rows(texels),(unsigned)PageWidth,
           (unsigned long long)texels,(unsigned long long)texels_mib_ceil(texels),
           (unsigned)max_rows,(unsigned long long)limit_texels,
           (unsigned long long)(limit_texels/65536u));
  return layout_err;
}
static const char *budget_overflow(uint64_t n,uint64_t i,uint64_t v,uint64_t t,uint64_t budget) {
  uint64_t total=n+i+v+t;
  snprintf(layout_err,sizeof layout_err,
           "Scene3D tables exceed a 2 GiB wgpu budget: need %llu uint4 texels (%llu MiB: "
           "nodes %llu, indices %llu, vertices %llu, atlas %llu MiB); limit is %llu MiB",
           (unsigned long long)total,(unsigned long long)texels_mib_ceil(total),
           (unsigned long long)texels_mib_ceil(n),(unsigned long long)texels_mib_ceil(i),
           (unsigned long long)texels_mib_ceil(v),(unsigned long long)texels_mib_ceil(t),
           (unsigned long long)(budget/65536u));
  return layout_err;
}
static size_t tile_bytes(const Exposure *e,unsigned rows) {
  Batch t={.origin=lo(6,e->height-rows),.rows=rows};
  return pt_tile(e,&t);
}
// Layout and descriptor order must be a function of this exposure alone,
// not of which mips happened to be decoded by previous seeks or edits.
static const Mips *bound_role(const Maps *m,unsigned j) {
  static const Mips empty={0};
  const Image *image=m->images+j/2;
  return image->active&(1u<<(j%2)) ? &image->role[j%2] : &empty;
}
// Says which extension that the shader lacks keeps a scene off it.
static const char *mat_ext_refusal(const BsMatExt *ext) {
  if (!ext) return NULL;
  if (ext->present_bits&~nap_bits) return "Scene3D Material3D.masks other than fuzz are unsupported on wgpu";
  if (ext->matte_group) return "Scene3D matte_group is unsupported on wgpu";
  return NULL;
}
const char *pt_layout(const Exposure *e,size_t storage,bool triangles,Layout *p) {
  const World *w=e->world;
  const Bank *bank=w->bank;
  if (w->spheres) return "Scene3D SphereCloud3D is unsupported on wgpu";
  const char *media=pt_media_refusal(w);
  if (media) return media;
  if (w->reveal) return "Scene3D PassReveal3D is unsupported on wgpu";
  if (w->fog3.x>0.f || w->fog3.y>0.f || w->fog3.z>0.f ||
      w->air0.y>0.f || w->air0.z>0.f || w->air1.x>0.f || w->air1.y>0.f)
    return "Scene3D extended Fog and Air3D fields are unsupported on wgpu";
  if (e->matte) {
    // Under auto/unset, fall back to CPU so matte is written instead of skipped;
    // explicit BLOODSHOT_TRACE=wgpu still renders other AOVs and skips matte.
    const char *mode=getenv("BLOODSHOT_TRACE");
    if (!mode || strcmp(mode,"wgpu")) return "Scene3D matte AOV is unsupported on wgpu";
  }
  for (unsigned j=0;j<w->count;j++) {
    const char *err=mat_ext_refusal(w->objects[j].ext);
    if (err) return err;
  }
  if (e->width>65535*8) return "Scene3D width exceeds wgpu dispatch limit";
  if (!p) return NULL;
  if (w->count*sizeof(DrawPacket)>storage) return "Scene3D draws exceed a wgpu storage buffer";
  *p=(Layout){.words=FuzzWords,.vertices=bank->packed_nv/8,.triangles=triangles};
  // Align the final BLAS as well as the end of the bank. If a pose
  // replaces it, its first leaf never shares a texel with the prefix.
  size_t last=bank->ns/4-1;
  for (size_t j=0;j<last;j++)
    size_mesh(p,bank->meshes+j);
  p->words=aligned(p->words);
  size_mesh(p,bank->meshes+last);
  p->words=aligned(p->words);
  for (unsigned j=0;j<w->count;j++) {
    const Mesh *m=w->objects[j].canopy;
    if (!m) continue;
    size_mesh(p,m);
    p->vertices=sat_add_sz(p->vertices,2ull*(m->span.count&CountMask));
  }
  p->nodes=sat_add_sz(p->nodes,w->tree.used);
  uint64_t tlas_words=w->tree.used ? (uint64_t)w->count+((uint64_t)w->tree.used+1ull)/2 : 0ull;
  if (w->light_tree) {
    const BsLightTreeHeader *hdr=(const BsLightTreeHeader *)w->light_tree;
    p->light_tree_words=bs_light_tree_buffer_size(hdr->finite_count,hdr->light_count,hdr->distant_count,NULL,NULL)/4u;
  }
  p->words=aligned(sat_add_sz(sat_add_sz(p->words,tlas_words),p->light_tree_words));
  const Maps *m=w->maps;
  p->sky=sat_add_sz(0,2ull*m->used);
  for (unsigned j=0;j<2*m->used;j++) {
    const Mips *img=bound_role(m,j);
    unsigned x=img->width,y=img->height;
    for (unsigned k=0;k<img->levels;k++) {
      p->sky=sat_add_sz(p->sky,(uint64_t)x*y);
      x=(x+1)/2; y=(y+1)/2;
    }
  }
  p->texels=sat_add_sz(p->sky,1u);
  if (w->dome) p->texels=sat_add_sz(p->texels,(uint64_t)w->dome->width*w->dome->height);
  // When any immutable table or geometry stream would exceed a storage
  // binding, address all four as unfiltered, byte-preserving texture pages.
  // Keep row width fixed at PageWidth (8192) so pages.wgsl.inc indexing
  // (i & 8191u, i >> 13u) is unchanged; only query the device limit when a
  // table exceeds the portable 8192-row baseline.
  uint64_t n=(uint64_t)p->nodes>UINT64_MAX/2 ? UINT64_MAX : (uint64_t)p->nodes*2u;
  uint64_t i=p->words ? ((uint64_t)p->words-1u)/4u+1u : 0u;
  uint64_t v=(uint64_t)p->vertices>UINT64_MAX/2 ? UINT64_MAX : (uint64_t)p->vertices*2u;
  uint64_t t=(uint64_t)p->texels;
  const struct { const char *name; uint64_t texels; } tables[4]={
    {"nodes",n},{"indices",i},{"vertices",v},{"atlas",t},
  };
  p->paged=false;
  for (unsigned k=0;k<4;k++) p->paged|=tables[k].texels>storage/16;
  if (p->paged) {
    uint64_t base_limit=(uint64_t)PageWidth*(uint64_t)MaxPages;
    uint64_t budget=2ull*base_limit;
    uint32_t max_rows=(uint32_t)MaxPages;
    for (unsigned k=0;k<4;k++) {
      if (tables[k].texels>base_limit) { max_rows=table_max_rows(); break; }
    }
    uint64_t limit=(uint64_t)PageWidth*max_rows;
    for (unsigned k=0;k<4;k++)
      if (tables[k].texels>limit)
        return table_overflow(tables[k].name,tables[k].texels,max_rows);
    if (n+i+v+t>budget) return budget_overflow(n,i,v,t,budget);
  }
  // A wide strip can spend more space on halos than on the image. Find
  // an admissible number of rows before committing to a device exposure.
  p->rows=262144/e->width;
  if (!p->rows) p->rows=1;
  if (p->rows>e->height) p->rows=e->height;
  // With light groups a pixel has up to six records.
  while (tile_bytes(e,p->rows)>storage || (e->groups && 6ull*p->rows*e->width*sizeof(Pixel)>storage)) {
    p->rows/=2;
    if (!p->rows) return "Scene3D fields exceed a wgpu storage buffer";
  }
  return NULL;
}
// For a small final mesh (<= 512 triangles), leave enough room for a sampled
// pose's SAH to split differently on every tap without reallocating. Larger
// final meshes grow via the capacity check in hierarchy().
static size_t with_slack(size_t size,size_t extra,size_t limit) {
  if (size>=limit) return size;
  return extra<=limit-size ? size+extra : limit;
}
static const char *hierarchy(Compute *g,TraceBuffers *b,const World *w,const Layout *p,
                             DrawPacket *draws,Batch *batch) {
  const Bank *bank=w->bank;
  size_t meshes=bank->ns/4;
  size_t nodes=(p->nodes ? p->nodes : 1)*sizeof(Node),words=p->words*4,vertices=p->vertices*32;
  // Three residency states: exact bank, identical prefix (including
  // indices and mesh ranges) with new pose, or full replacement. The
  // prefix stamp is the version at its last change. The device may have
  // missed host versions due to validation failures or CPU exposures.
  bool replace=b->bank_version<bank->prefix || p->paged!=(b->nodes.view!=NULL) || p->triangles!=b->triangles ||
               nodes>b->nodes.capacity || words>b->indices.capacity || vertices>b->vertices.capacity;
  size_t first=replace ? 0 : b->bank_version==bank->version ? meshes : meshes-1;
  Stream s={.eye=load3(w->c)};
  if (replace) {
    b->bank_version=0;
    uint32_t *roots=realloc(b->roots,meshes*8);
    if (!roots) return "cannot allocate mesh roots";
    b->roots=roots;
    b->triangles=p->triangles;
    const Mesh *last=bank->meshes+meshes-1;
    size_t n=last->span.length/3;
    if (n && n<=512 && meshes>1) {
      size_t extra=2*n-1-last->tree.used,limit=p->paged ? (size_t)PageWidth*table_max_rows()*16 : g->storage;
      nodes=with_slack(nodes,extra*sizeof(Node),limit);
      words=with_slack(words,aligned(extra/2)*4,limit);
    }
    if (!pt_reserve(g,&b->nodes,p->paged,nodes) || !pt_reserve(g,&b->indices,p->paged,words) ||
        !pt_reserve(g,&b->vertices,p->paged,vertices)) return "cannot reserve Scene3D geometry";
  } else if (first==meshes) {
    s.base=b->node_count;
    s.offset=b->index_count;
  } else {
    s.base=b->roots[2*first];
    s.offset=b->pose_word;
  }
  size_t need_nodes=p->nodes-s.base,need_words=p->words-s.offset;
  s.nodes=need_nodes ? malloc(need_nodes*sizeof(Node)) : NULL;
  s.words=need_words ? calloc(need_words,4) : NULL;
  if ((need_nodes && !s.nodes) || (need_words && !s.words)) {
    free(s.nodes);
    free(s.words);
    return "cannot pack Scene3D hierarchy";
  }
  if (replace) {
    memcpy(s.words,k_fuzz_ltc,sizeof k_fuzz_ltc);
    s.nw=FuzzWords;
  }
  if (first<meshes) {
    size_t cut=replace ? 0 : 8ull*bank->meshes[first].span.start;
    pt_write(g,&b->vertices,cut*4,bank->vertices+cut,(bank->packed_nv-cut)*4);
    for (size_t j=first;j<meshes;j++) {
      const Mesh *mesh=bank->meshes+j;
      if (j+1==meshes) {
        s.nw=aligned(s.nw);
        b->pose_word=s.offset+s.nw;
      }
      b->roots[2*j]=s.base+s.nn;
      if (mesh->tree.used) append(&s,&mesh->tree,bank,&mesh->span,NULL);
      b->roots[2*j+1]=s.offset+s.nw;
      if (p->triangles) triples(&s,bank,&mesh->span);
    }
    b->node_count=s.base+s.nn;
    s.nw=aligned(s.nw);
    b->index_count=s.offset+s.nw;
  }
  size_t next=bank->packed_nv/8;
  for (unsigned j=0;j<w->count;j++) {
    const Object *o=w->objects+j;
    const Mesh *mesh=o->canopy;
    if (!mesh) { draws[j].mesh=b->roots[2*o->mesh+(p->triangles && !o->rope)]; continue; }
    // Instances can share a rest mesh but not a pose: move both endpoints
    // together and use absolute indices just like any other swept BLAS.
    draws[j].mesh=s.base+s.nn;
    Span span=mesh->span;
    size_t count=2ull*(span.count&CountMask);
    span.start=next;
    append(&s,&mesh->tree,bank,&span,NULL);
    pt_write(g,&b->vertices,next*32,mesh->posed,count*32);
    next+=count;
  }
  batch->top=s.base+s.nn;
  if (w->tree.used) append(&s,&w->tree,bank,NULL,p->triangles ? w : NULL);
  if (batch->top==s.base+s.nn) batch->top=UINT32_MAX;
  batch->light_tree=0;
  if (p->light_tree_words) {
    batch->light_tree=(uint32_t)(s.offset+s.nw);
    memcpy(s.words+s.nw,w->light_tree,p->light_tree_words*4);
    s.nw+=p->light_tree_words;
  }
  if (s.nn) pt_write(g,&b->nodes,s.base*sizeof(Node),s.nodes,s.nn*sizeof(Node));
  free(s.nodes);
  if (s.nw) pt_write(g,&b->indices,s.offset*4,s.words,aligned(s.nw)*4);
  free(s.words);
  b->bank_version=bank->version;
  return NULL;
}
enum { AtlasSlots=4 };
typedef struct {
  uint64_t stamp;
  size_t first;
  uint32_t width,height,levels;
} AtlasEntry;
typedef struct {
  const TraceBuffers *owner;
  const void *backing;
  uint64_t maps_version,used_tick;
  AtlasEntry *roles;
  unsigned role_count;
  AtlasEntry sky;
  size_t sentinel;
  bool paged,valid;
} AtlasSnap;
typedef struct {
  uint64_t tick;
  AtlasSnap slots[AtlasSlots];
} AtlasCache;
static pthread_once_t atlas_once=PTHREAD_ONCE_INIT;
static pthread_key_t atlas_key;
static bool atlas_key_ok;
static void atlas_cache_drop(void *ptr) {
  AtlasCache *c=ptr;
  if (!c) return;
  for (unsigned i=0;i<AtlasSlots;i++) free(c->slots[i].roles);
  free(c);
}
static void atlas_init_key(void) {
  atlas_key_ok=pthread_key_create(&atlas_key,atlas_cache_drop)==0;
}
// Per-thread LRU keyed by TraceBuffers (kept out of packet.h) and validated
// against non-zero b->maps_version so dispatch.c's error reset or a fresh
// zeroed TraceBuffers always forces a full upload.
static AtlasSnap *atlas_snap_get(const TraceBuffers *b) {
  pthread_once(&atlas_once,atlas_init_key);
  if (!atlas_key_ok) return NULL;
  AtlasCache *c=pthread_getspecific(atlas_key);
  if (!c) {
    c=calloc(1,sizeof *c);
    if (!c) return NULL;
    if (pthread_setspecific(atlas_key,c)!=0) { free(c); return NULL; }
  }
  AtlasSnap *pick=c->slots;
  for (unsigned i=0;i<AtlasSlots;i++) {
    AtlasSnap *s=c->slots+i;
    if (s->owner==b) { pick=s; break; }
    if (s->used_tick<pick->used_tick) pick=s;
  }
  if (pick->owner!=b) { pick->valid=false; pick->owner=b; }
  pick->used_tick=++c->tick;
  return pick;
}
static bool atlas_same(const AtlasEntry *a,const AtlasEntry *b) {
  return a->stamp && a->stamp==b->stamp && a->first==b->first &&
         a->width==b->width && a->height==b->height && a->levels==b->levels;
}
typedef struct {
  Compute *g;
  Table *table;
  V4 *buf;
  size_t window,start,filled;
} AtlasStage;
static void stage_flush(AtlasStage *s) {
  if (!s->filled) return;
  pt_write(s->g,s->table,s->start*sizeof(V4),s->buf,s->filled*sizeof(V4));
  s->start+=s->filled;
  s->filled=0;
}
static void stage_seek(AtlasStage *s,size_t pos) {
  if (s->filled && s->start+s->filled==pos) return;
  stage_flush(s);
  s->start=pos;
}
static const char *atlas(Compute *g,TraceBuffers *b,const World *w,const Layout *plan) {
  const Dome *sky=w->dome;
  const Maps *m=w->maps;
  uint64_t sky_stamp=sky ? sky->stamp : 0;
  Table *table=&b->atlas;
  const void *backing=plan->paged ? (const void *)table->view : (const void *)table->buffer.handle;
  AtlasSnap *snap=atlas_snap_get(b);
  bool snap_ok=snap && snap->valid && b->maps_version!=0 &&
               snap->maps_version==b->maps_version && snap->paged==plan->paged &&
               backing!=NULL && snap->backing==backing;
  if (b->maps_version==m->version && b->sky==(sky ? sky->source : 0) &&
      plan->paged==(table->view!=NULL) &&
      (!snap || (snap_ok && snap->sky.stamp==sky_stamp))) return NULL;
  size_t need=plan->texels*sizeof(V4);
  // Check reuse before pt_reserve so a freed-and-reallocated handle at the
  // same address can never pass as the previous GPU allocation.
  bool kept=table->capacity>=need && plan->paged==(table->view!=NULL);
  bool incremental=snap_ok && kept;
  b->maps_version=0;
  if (snap) snap->valid=false;
  if (!pt_reserve(g,table,plan->paged,need)) return "cannot reserve Scene3D atlas";
  unsigned roles=2*m->used;
  AtlasEntry *next=roles ? malloc((size_t)roles*sizeof(AtlasEntry)) : NULL;
  if (roles && !next) return "cannot stage Scene3D textures";
  size_t first=roles;
  for (unsigned j=0;j<roles;j++) {
    const Mips *p=bound_role(m,j);
    next[j]=(AtlasEntry){p->stamp,first,p->width,p->height,p->levels};
    unsigned x=p->width,y=p->height;
    for (unsigned k=0;k<p->levels;k++) {
      first+=(size_t)x*y;
      x=(x+1)/2; y=(y+1)/2;
    }
  }
  AtlasEntry next_sky={sky_stamp,first,sky ? sky->width : 0,sky ? sky->height : 0,sky ? 1u : 0u};
  size_t sky_texels=sky ? (size_t)sky->width*sky->height : 0;
  size_t sentinel=first+sky_texels;
  bool hdr_dirty=!incremental || snap->role_count!=roles;
  if (!hdr_dirty) {
    for (unsigned j=0;j<roles;j++) {
      const AtlasEntry *a=&snap->roles[j],*c=&next[j];
      if (a->width!=c->width || a->height!=c->height ||
          a->first!=c->first || a->levels!=c->levels) {
        hdr_dirty=true;
        break;
      }
    }
  }
  bool sky_dirty=sky_texels && (!incremental || !atlas_same(&snap->sky,&next_sky));
  bool sent_dirty=!incremental || snap->sentinel!=sentinel;
  size_t run=hdr_dirty ? roles : 0,max_span=run;
  for (unsigned j=0;j<roles;j++) {
    size_t len=(j+1<roles ? next[j+1].first : next_sky.first)-next[j].first;
    if (!len) continue;
    bool dirty=!incremental || j>=snap->role_count || !atlas_same(&snap->roles[j],&next[j]);
    run=dirty ? run+len : 0;
    if (run>max_span) max_span=run;
  }
  if (sky_texels) {
    run=sky_dirty ? run+sky_texels : 0;
    if (run>max_span) max_span=run;
  }
  if (sent_dirty) {
    run+=1;
    if (run>max_span) max_span=run;
  }
  if (max_span) {
    // A single longitude-latitude image can already be hundreds of MiB;
    // consume each dirty mip directly within a bounded transfer window,
    // sized down to the largest contiguous dirty span for small updates.
    size_t window=1u<<20;
    if (max_span<window) window=max_span;
    V4 *buf=malloc(window*sizeof(V4));
    if (!buf) { free(next); return "cannot stage Scene3D textures"; }
    AtlasStage st={g,table,buf,window,0,0};
    if (hdr_dirty && roles) {
      stage_seek(&st,0);
      for (unsigned j=0;j<roles;j++) {
        // The first texel can be beyond 2^24. Descriptors are raw uint4;
        // converting this offset to float rounds into a neighbouring image.
        uint32_t header[4]={next[j].width,next[j].height,(uint32_t)next[j].first,next[j].levels};
        memcpy(st.buf+st.filled++,header,sizeof header);
        if (st.filled==st.window) stage_flush(&st);
      }
    }
    for (unsigned j=0;j<=roles;j++) {
      const Mips *p=NULL;
      if (j<roles) {
        if (!next[j].levels || (incremental && j<snap->role_count && atlas_same(&snap->roles[j],&next[j])))
          continue;
        p=bound_role(m,j);
        stage_seek(&st,next[j].first);
      } else {
        if (!sky_dirty) continue;
        stage_seek(&st,next_sky.first);
      }
      unsigned x=p ? p->width : sky->width;
      unsigned y=p ? p->height : sky->height;
      unsigned levels=p ? p->levels : 1u;
      for (unsigned k=0;k<levels;k++) {
        const V *in=p ? p->pixels[k] : sky->pixels;
        size_t count=(size_t)x*y,i=0;
        while (i<count) {
          size_t n=st.window-st.filled;
          if (n>count-i) n=count-i;
          if (p) {
            for (size_t q=0;q<n;q++)
              st.buf[st.filled+q]=(V4){in[i+q].x,in[i+q].y,in[i+q].z,p->alpha[k] ? p->alpha[k][i+q] : 1};
          } else {
            for (size_t q=0;q<n;q++)
              st.buf[st.filled+q]=(V4){in[i+q].x,in[i+q].y,in[i+q].z,sky->cdf[i+q]};
          }
          st.filled+=n; i+=n;
          if (st.filled==st.window) stage_flush(&st);
        }
        x=(x+1)/2; y=(y+1)/2;
      }
    }
    if (sent_dirty) {
      stage_seek(&st,sentinel);
      st.buf[st.filled++]=(V4){0,0,0,1};
    }
    stage_flush(&st);
    free(buf);
  }
  if (snap) {
    free(snap->roles);
    snap->roles=next;
    snap->role_count=roles;
    snap->sky=next_sky;
    snap->sentinel=sentinel;
    snap->backing=plan->paged ? (const void *)table->view : (const void *)table->buffer.handle;
    snap->maps_version=m->version;
    snap->paged=plan->paged;
    snap->valid=true;
  } else {
    free(next);
  }
  b->maps_version=m->version;
  b->sky=sky ? sky->source : 0;
  return NULL;
}
const char *pt_pack(Compute *gpu,TraceBuffers *b,const World *w,const Layout *plan,Batch *batch) {
  b->nodes.written=b->indices.written=b->vertices.written=b->atlas.written=0;
  const char *err=atlas(gpu,b,w,plan);
  if (err) return err;
  memcpy(batch->camera,w->c,sizeof batch->camera);
  batch->map_pitch=w->map_pitch;
  batch->pilots=w->pilots;
  batch->mists=w->mists;
  batch->dispersion=w->dispersion;
  batch->contact_range=w->contact_range;
  batch->contact_loss=w->contact_loss;
  batch->glass=(V4){w->inner_reflection};
  batch->fog_sun_inscatter=w->fog_sun_inscatter;
  batch->fog_anisotropy=w->fog_anisotropy;
  batch->light_tree=0;
  batch->fog0=w->fog0;
  batch->fog1=w->fog1;
  batch->lights=w->light_count;
  pick_lamps(w,batch);
  batch->sky=plan->sky; batch->env_p=w->env_p;
  batch->sw=w->dome ? w->dome->width : 1;
  batch->sh=w->dome ? w->dome->height : 1;
  size_t bytes=w->count*sizeof(DrawPacket);
  DrawPacket *packet=malloc(bytes);
  if (!packet) return "cannot stage Scene3D draw packets";
  err=hierarchy(gpu,b,w,plan,packet,batch);
  if (err) { free(packet); return err; }
  for (unsigned j=0;j<w->count;j++) {
    const Object *o=w->objects+j;
    DrawPacket *p=packet+j;
    p->m=o->m;
    p->nx.xyz=o->dual.x; p->nx.w=o->area;
    p->ny.xyz=o->dual.y; p->ny.w=o->pmf;
    p->nz.xyz=o->dual.z; p->nz.w=o->cdf;
    uint8_t prio=pt_obj_prio(o);
    // Ray masks end at bit 8; packet.h explains the rest.
    p->mask=o->mask|(uint32_t)prio<<MaskPriority;
    if (o->m.medium.w<=1.f && pt_obj_is_dielectric(o,prio)) p->mask|=MaskAir;
    if (o->null_med) p->mask|=MaskHull;
    if (pt_medium_of_obj(w,o)) p->mask|=o->ext->medium_id<<MaskMedium;
    uint32_t count=o->canopy ? o->canopy->span.count : w->bank->meshes[o->mesh].span.count;
    p->span=count;
    p->light=j<w->light_count || j>=w->count-w->mists ? w->lights[j] : 0;
  }
  bool ok=bs_upload(gpu,&b->objects,packet,bytes);
  free(packet);
  return ok ? NULL : "cannot upload Scene3D draws";
}

// What Material3D.weave, the fuzz masks, specular_aa, triplanar_scale and weather hold. See cloth.wgsl.inc.
bool pt_cloth_on(const BsMatExt *ext) {
  return ext && (ext->weave_warp || ext->sheer || (ext->fiber_tt&0x00ff00ffu) || (ext->present_bits&nap_bits) || ext->specular_aa!=0.f ||
                 ext->triplanar_scale>0.f || ext->weather_flags);
}
bool pt_cloth_planes(const BsMatExt *ext) {
  uint32_t refs=ext->weave_warp;
  for (unsigned k=BS_MAT_EXT_FUZZ_WEIGHT;k<=BS_MAT_EXT_FUZZ_COLOR;k++)
    if (ext->present_bits&(1u<<k)) refs|=ext->slots[k];
  return ext->triplanar_scale>0.f || (refs&BS_MASK_TRIPLANAR_BIT) || (ext->weather_flags&BS_WEATHER_WETNESS_MESH_UV);
}
static V4 four(const float *a) { return (V4){a[0],a[1],a[2],a[3]}; }
const char *pt_cloth(Compute *g,TraceBuffers *b,const World *w,const Batch *batch) {
  if (batch->cloth==batch->di_base) return NULL;
  V4 *rows=calloc((size_t)ClothRows*w->count,sizeof(V4));
  if (!rows) return "cannot allocate Scene3D cloth";
  for (unsigned j=0;j<w->count;j++) {
    const Object *o=w->objects+j;
    if (o->m.finish.w!=0 || !pt_cloth_on(o->ext)) continue;
    V4 *row=rows+(size_t)ClothRows*j;
    row[0]=pt_unpack_unorm4x8(o->ext->weft_finish);
    row[1]=pt_unpack_unorm4x8(o->ext->sheer);
    row[2]=pt_unpack_unorm4x8(o->ext->fiber_tt);
    row[2].w=o->ext->weft_anisotropy;
    row[3]=pt_unpack_unorm4x8(o->ext->fiber_tint);
    row[6]=four(o->ext->ao);
    row[7]=four(o->ext->mottle);
    row[8]=four(o->ext->top);
    row[9]=four(o->ext->grime);
    row[10]=four(o->ext->weather_params);
    row[11]=(V4){o->ext->grime_base_y,o->ext->top_threshold,o->ext->streak_scale,(float)(o->ext->weather_flags&BS_WEATHER_SURFACE_MASK)};
    // A MaskRef has 23 bits, which a float holds exactly.
    row[4].x=(float)o->ext->weave_warp;
    for (unsigned k=0;k<3;k++)
      if (o->ext->present_bits&(1u<<(BS_MAT_EXT_FUZZ_WEIGHT+k))) row[4][k+1]=(float)o->ext->slots[BS_MAT_EXT_FUZZ_WEIGHT+k];
    row[5]=(V4){1,o->ext->specular_aa,o->ext->triplanar_scale,(o->ext->weather_flags&BS_WEATHER_WETNESS_MESH_UV)!=0};
  }
  wgpuQueueWriteBuffer(g->queue,b->aux.handle,(size_t)batch->cloth*sizeof(V4),rows,(size_t)ClothRows*w->count*sizeof(V4));
  free(rows);
  return NULL;
}
// Read-only within the path kernel. Keep the whole (ping-ponged) probe
// lattice across strips, but only the usable rows of reservoir/backdrop.
// Explicit halo means an edge pixel has the same neighbours at any tiling.
size_t pt_tile(const Exposure *e,Batch *t) {
  const World *w=e->world;
  const float *c=w->c;
  unsigned width=e->width,height=e->height;
  t->cells=c[BS_CAM_PROBE_ITERS] ? c[BS_CAM_PROBE_W]*c[BS_CAM_PROBE_H]*c[BS_CAM_PROBE_D] : 0;
  size_t words=t->cells*2ull*sizeof(Probe)/sizeof(V4);
  t->coal=words;
  words+=pt_clusters(w,t);
  t->cloth=words;
  for (unsigned j=0;j<w->count;j++)
    if (pt_cloth_on(w->objects[j].ext)) { words+=(size_t)ClothRows*w->count; break; }
  t->di_base=words;
  if (c[BS_CAM_DI_CANDIDATES] && (w->light_count || w->dome)) {
    unsigned last=t->origin+t->rows+6;
    if (last>height) last=height;
    t->di_origin=t->origin>6 ? t->origin-6 : 0;
    t->di_rows=last-t->di_origin;
    t->di_fields=pt_fields(e);
    words+=(size_t)t->di_rows*width*t->di_fields*sizeof(Reservoir)/sizeof(V4);
  }
  t->backdrop=UINT32_MAX;
  if (e->backdrop) {
    t->backdrop=words;
    words+=(size_t)t->rows*width;
  }
  return (words ? words : 1)*sizeof(V4);
}
