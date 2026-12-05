/*
 * PS3 Custom Toolchain — sdk/include/cell/gcm/gcm_debug.h
 *
 * The internal hook every command writer calls once per completed packet.
 * Without CELL_GCM_DEBUG it expands to nothing and does not evaluate its
 * arguments, so a normal build's code and words are unchanged.  With
 * CELL_GCM_DEBUG the packet goes to the checker in libgcm_cmddbg.a, which
 * reads only the given extent.  The public debug API (cellGcmDebugCheck
 * and the rest) is declared in <cell/gcm.h>.
 */
#ifndef PS3TC_CELL_GCM_DEBUG_H
#define PS3TC_CELL_GCM_DEBUG_H

#include <stdint.h>

#ifdef CELL_GCM_DEBUG

#ifdef __cplusplus
extern "C" {
#endif

/* Check one completed packet: the header at start[0] and its payload, never
 * more than nwords words.  nwords == 0 reads nothing.  Returns at once when
 * checking is disabled or a check is already running on this thread. */
void ps3tc_gcm_debug_check_span(const uint32_t *start, uint32_t nwords);

/* Check only a packet's header against the words reserved for it (count
 * fits nwords - 1).  For writers whose payload the caller fills later. */
void ps3tc_gcm_debug_check_header(const uint32_t *start, uint32_t nwords);

/* Check the texture description a texture-load writer just encoded (the
 * same rules as cellGcmDebugTextureCheck), and mark its first packet so the
 * packet check that follows does not report the same fields again.  Call it
 * after the words are written, before PS3TC_GCM_DEBUG_PACKET. */
void ps3tc_gcm_debug_texture(const uint32_t *packet, const void *texture, uint8_t border);

#ifdef __cplusplus
}
#endif

#define PS3TC_GCM_DEBUG_TEXTURE(packet, texture, border) \
	ps3tc_gcm_debug_texture((const uint32_t *)(packet), (const void *)(texture), (uint8_t)(border))
#define PS3TC_GCM_DEBUG_PACKET(start, nwords) \
	ps3tc_gcm_debug_check_span((const uint32_t *)(start), (uint32_t)(nwords))
#define PS3TC_GCM_DEBUG_HEADER(start, nwords) \
	ps3tc_gcm_debug_check_header((const uint32_t *)(start), (uint32_t)(nwords))
/* Remember where a writer's reserved words start, for the packet hook at
 * its end (the writer may advance its own pointer while writing). */
#define PS3TC_GCM_DEBUG_KEEP(ptr) const uint32_t *const ps3tc_gcm_dbg_start = (ptr)

#else

/* No-ops that do not evaluate (or even expand) their arguments. */
#define PS3TC_GCM_DEBUG_PACKET(start, nwords) ((void)0)
#define PS3TC_GCM_DEBUG_HEADER(start, nwords) ((void)0)
#define PS3TC_GCM_DEBUG_TEXTURE(packet, texture, border) ((void)0)
#define PS3TC_GCM_DEBUG_KEEP(ptr) ((void)0)

#endif /* CELL_GCM_DEBUG */

#endif /* PS3TC_CELL_GCM_DEBUG_H */
