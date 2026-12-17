// The functions of libedgepost that take vectors, with pointers instead, for
// edgepost-pixel-test.py.
#include <edge/post/edgepost_ppu.h>

#include "post_core.h"
#include "post_limits.h"

struct EdgePostRsxTileParams { uint32_t prime, factor, base_adr, bank_sense; };

extern "C" {

#define GAUSS_ACROSS(NAME) \
    void edgePost##NAME(void *, const void *, uint32_t, Floats); \
    void p_##NAME(void *out, const void *in, uint32_t, uint32_t count, const Floats *w) { edgePost##NAME(out, in, count, *w); }
#define GAUSS_DOWN(NAME) \
    void edgePost##NAME(void *, const void *, uint32_t, uint32_t, Floats); \
    void p_##NAME(void *out, const void *in, uint32_t stride, uint32_t count, const Floats *w) { edgePost##NAME(out, in, stride, count, *w); }
GAUSS_ACROSS(Gauss7x1_8)
GAUSS_ACROSS(Gauss7x1F)
GAUSS_DOWN(Gauss1x7_8)
GAUSS_DOWN(Gauss1x7F)

// Byte numbers of a shuffle as the PS3 counts them.
static Order order(const uint8_t *p) { return (Order)load_bytes(p); }

#define MODULATE(NAME) \
    void edgePost##NAME(void *, const void *, Order, const void *, Order, uint32_t); \
    void p_##NAME(void *out, const void *a, const uint8_t *s, const void *b, const uint8_t *t, uint32_t n) { edgePost##NAME(out, a, order(s), b, order(t), n); }
MODULATE(Modulate8)
MODULATE(ModulateFX16)
void edgePostConstantModulate8(void *, const void *, Order, Order, uint32_t);
void p_ConstantModulate8(void *out, const void *a, const uint8_t *s, const uint8_t *c, uint32_t n) { edgePostConstantModulate8(out, a, order(s), order(c), n); }
void edgePostCombine(void *, const void *, const void *, Order, uint32_t);
void p_Combine(void *out, const void *a, const void *b, const uint8_t *s, uint32_t n) { edgePostCombine(out, a, b, order(s), n); }

#define ADD(NAME) \
    void edgePost##NAME(void *, const void *, const void *, Words, uint32_t); \
    void p_##NAME(void *out, const void *a, const void *b, uint32_t m, uint32_t n) { edgePost##NAME(out, a, b, (Words)splat_u(m), n); }
ADD(AddSat8)
ADD(AddSatFX16)

#define CAPTURE(NAME) \
    void edgePost##NAME(void *, const void *, uint32_t, Floats, Floats, Floats); \
    void p_##NAME(void *out, const void *in, uint32_t n, float e, float l, float r) { edgePost##NAME(out, in, n, splat(e), splat(l), splat(r)); }
CAPTURE(BloomCapture8)
CAPTURE(BloomCaptureFX16)

struct TestImage { uint32_t dir, ea, pitch, width, height, size, border_x, border_y, multiplier, tiled, base, bank; };
uint32_t p_SelectTileSize(const uint32_t *candidates, uint32_t count, const TestImage *images, uint32_t image_count, uint32_t heap)
{
    EdgePostImage all[4];
    for (uint32_t i = 0; i < image_count; ++i) {
        const TestImage &t = images[i];
        all[i] = EdgePostImage((EdgePostTileDir)t.dir, 0, t.width, t.height, t.size, t.border_x, t.border_y, t.multiplier);
        all[i].m_ea = t.ea;
        all[i].m_pitch = t.pitch;
        all[i].m_tiled = t.tiled;
        all[i].m_regionBase = t.base;
        all[i].m_bankSense = t.bank;
    }
    return edgePostSelectTileSize(candidates, count, all, image_count, heap);
}

// What the SPU gets for the first picture of a stage.
uint32_t p_SetupTiled(uint32_t ea, uint32_t base, uint32_t bank, uint32_t w, uint32_t h, uint32_t *out)
{
    EdgePostImage p = edgePostMakeRsxTiledImage(kEdgePostInputTile, 0, 0, bank, w, h);
    p.m_ea = ea;
    p.m_regionBase = base;
    EdgePostProcessStage s;
    edgePostSetupStage(&s, &p, 1);
    const EdgePostSourceTile &t = s.sources[0];
    const uint32_t v[] = { s.numTileX, s.numTileY, t.width, t.height, t.rsxtiled, t.addressEa, ps3dk_post::region_base(t.pitch),
                           ps3dk_post::region_pitch(t.pitch), ps3dk_post::region_bank(t.pitch) };
    for (uint32_t x : v) *out++ = x;
    return p.m_pitch;
}

void edgePostSetTileConfiguration(uint32_t, uint32_t, uint32_t, EdgePostRsxTileParams *);
Words edgePostLinearToTileAddress(Words, const EdgePostRsxTileParams *);
void p_LinearToTile(uint32_t base, uint32_t pitch, uint32_t bank, uint32_t *addresses, uint32_t count)
{
    EdgePostRsxTileParams p;
    edgePostSetTileConfiguration(base, pitch, bank, &p);
    for (uint32_t i = 0; i < count; i += 4) {
        Words v = { addresses[i], addresses[i + 1], addresses[i + 2], addresses[i + 3] };
        v = edgePostLinearToTileAddress(v, &p);
        for (int k = 0; k < 4; ++k) addresses[i + k] = v[k];
    }
}

}
