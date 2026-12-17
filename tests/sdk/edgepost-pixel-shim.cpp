// The functions of libedgepost that take vectors, with pointers instead, for
// edgepost-pixel-test.py.
#include "post_core.h"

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

}
