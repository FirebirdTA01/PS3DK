/* Event, option and limit values of <np.h>'s matching library, spot-checked one
 * per group.  Run by np-matching2-constants-test.sh. */
#include <np.h>
#define SAME(name, value) _Static_assert(SCE_NP_MATCHING2_##name == (value), #name)
SAME(CONTEXT_EVENT_StartOver, 0x6f01);
SAME(REQUEST_EVENT_SearchRoom, 0x0106);
SAME(REQUEST_EVENT_SignalingGetPingInfo, 0x0e01);
SAME(ROOM_EVENT_Kickedout, 0x1103);
SAME(ROOM_EVENT_UpdatedSignalingOptParam, 0x1108);
SAME(ROOM_MSG_EVENT_Message, 0x2102);
SAME(LOBBY_EVENT_LobbyDestroyed, 0x3203);
SAME(LOBBY_MSG_EVENT_Invitation, 0x4202);
SAME(EVENT_CAUSE_NP_SIGNED_OUT, 8);
SAME(EVENT_DATA_MAX_SIZE_RoomMessageInfo, 1407);
SAME(MAX_SIZE_UserInfo, 704);
SAME(SEARCH_ROOM_OPTION_RANDOM, 0x10);
SAME(ROOM_FLAG_ATTR_CLOSED, 0x40000000);
SAME(ROOM_SEARCHABLE_INT_ATTR_EXTERNAL_8_ID, 0x0053);
SAME(ERROR_INVALID_OPT_SIZE, 0x80022315);
SAME(SERVER_ERROR_PASSWORD_MISMATCH, 0x80022b17);
SAME(RANGE_FILTER_MAX, 20);
int len_member(const SceNpMatching2PresenceOptionData *d) { return d->len; }
