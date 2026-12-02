/*
 * np-matching2-layout-test.c - the event and record types <cell/np2/matching2.h>
 * exchanges with the NP Matching2 library must have the system layout in both
 * PPU data models: the library writes them by byte offset.

 * Records the server reports carry 24-byte internal attribute records
 * (SceNpMatching2RoomBinAttrInternal, ...), not 12-byte SceNpMatching2BinAttr;
 * the pointee-size asserts hold every such pointer to its record size.

 * Compiled (not run) by np-matching2-layout-test.sh; every assert is a
 * compile-time check.
 */
#include <stddef.h>
#include <cell/np2/matching2.h>

#if defined(__cplusplus)
#define LAYOUT_ASSERT(cond, msg) static_assert(cond, msg)
#else
#define LAYOUT_ASSERT(cond, msg) _Static_assert(cond, msg)
#endif

#define SIZE(T, n)       LAYOUT_ASSERT(sizeof(T) == (n), #T " size")
#define AT(T, f, n)      LAYOUT_ASSERT(offsetof(T, f) == (n), #T "." #f " offset")
#define POINTEE(T, f, n) LAYOUT_ASSERT(sizeof(*((T *)0)->f) == (n), #T "." #f " pointee size")
/* An array of PRX pointers: each element is 4 bytes in both data models,
 * and points at a record of n bytes. */
#define ELEMENTS(T, f, n) \
    LAYOUT_ASSERT(sizeof(*((T *)0)->f) == 4, #T "." #f " element width"); \
    LAYOUT_ASSERT(sizeof(**((T *)0)->f) == (n), #T "." #f " element pointee size")

SIZE(SceNpMatching2BinSearchFilter, 16);
AT(SceNpMatching2BinSearchFilter, searchOperator, 0);
AT(SceNpMatching2BinSearchFilter, attr, 4);

SIZE(SceNpMatching2CreateJoinRoomRequest, 112);
AT(SceNpMatching2CreateJoinRoomRequest, worldId, 0);
AT(SceNpMatching2CreateJoinRoomRequest, lobbyId, 8);
AT(SceNpMatching2CreateJoinRoomRequest, maxSlot, 16);
AT(SceNpMatching2CreateJoinRoomRequest, flagAttr, 20);
AT(SceNpMatching2CreateJoinRoomRequest, roomBinAttrInternal, 24);
AT(SceNpMatching2CreateJoinRoomRequest, roomBinAttrInternalNum, 28);
AT(SceNpMatching2CreateJoinRoomRequest, roomSearchableIntAttrExternal, 32);
AT(SceNpMatching2CreateJoinRoomRequest, roomSearchableIntAttrExternalNum, 36);
AT(SceNpMatching2CreateJoinRoomRequest, roomSearchableBinAttrExternal, 40);
AT(SceNpMatching2CreateJoinRoomRequest, roomSearchableBinAttrExternalNum, 44);
AT(SceNpMatching2CreateJoinRoomRequest, roomBinAttrExternal, 48);
AT(SceNpMatching2CreateJoinRoomRequest, roomBinAttrExternalNum, 52);
AT(SceNpMatching2CreateJoinRoomRequest, roomPassword, 56);
AT(SceNpMatching2CreateJoinRoomRequest, groupConfig, 60);
AT(SceNpMatching2CreateJoinRoomRequest, groupConfigNum, 64);
AT(SceNpMatching2CreateJoinRoomRequest, passwordSlotMask, 68);
AT(SceNpMatching2CreateJoinRoomRequest, allowedUser, 72);
AT(SceNpMatching2CreateJoinRoomRequest, allowedUserNum, 76);
AT(SceNpMatching2CreateJoinRoomRequest, blockedUser, 80);
AT(SceNpMatching2CreateJoinRoomRequest, blockedUserNum, 84);
AT(SceNpMatching2CreateJoinRoomRequest, joinRoomGroupLabel, 88);
AT(SceNpMatching2CreateJoinRoomRequest, roomMemberBinAttrInternal, 92);
AT(SceNpMatching2CreateJoinRoomRequest, roomMemberBinAttrInternalNum, 96);
AT(SceNpMatching2CreateJoinRoomRequest, teamId, 100);
AT(SceNpMatching2CreateJoinRoomRequest, sigOptParam, 104);
POINTEE(SceNpMatching2CreateJoinRoomRequest, groupConfig, 16);

SIZE(SceNpMatching2GetLobbyInfoListResponse, 16);
AT(SceNpMatching2GetLobbyInfoListResponse, range, 0);
AT(SceNpMatching2GetLobbyInfoListResponse, lobbyDataExternal, 12);
POINTEE(SceNpMatching2GetLobbyInfoListResponse, lobbyDataExternal, 64);

SIZE(SceNpMatching2GetLobbyMemberDataInternalListResponse, 8);
AT(SceNpMatching2GetLobbyMemberDataInternalListResponse, lobbyMemberDataInternal, 0);
AT(SceNpMatching2GetLobbyMemberDataInternalListResponse, lobbyMemberDataInternalNum, 4);
POINTEE(SceNpMatching2GetLobbyMemberDataInternalListResponse, lobbyMemberDataInternal, 80);

SIZE(SceNpMatching2GetLobbyMemberDataInternalResponse, 4);
AT(SceNpMatching2GetLobbyMemberDataInternalResponse, lobbyMemberDataInternal, 0);
POINTEE(SceNpMatching2GetLobbyMemberDataInternalResponse, lobbyMemberDataInternal, 80);

SIZE(SceNpMatching2GetRoomMemberDataExternalListResponse, 8);
AT(SceNpMatching2GetRoomMemberDataExternalListResponse, roomMemberDataExternal, 0);
AT(SceNpMatching2GetRoomMemberDataExternalListResponse, roomMemberDataExternalNum, 4);
POINTEE(SceNpMatching2GetRoomMemberDataExternalListResponse, roomMemberDataExternal, 64);

SIZE(SceNpMatching2IntSearchFilter, 12);
AT(SceNpMatching2IntSearchFilter, searchOperator, 0);
AT(SceNpMatching2IntSearchFilter, attr, 4);

SIZE(SceNpMatching2JoinLobbyResponse, 4);
AT(SceNpMatching2JoinLobbyResponse, lobbyDataInternal, 0);
POINTEE(SceNpMatching2JoinLobbyResponse, lobbyDataInternal, 48);

SIZE(SceNpMatching2LobbyBinAttrInternal, 24);
AT(SceNpMatching2LobbyBinAttrInternal, updateDate, 0);
AT(SceNpMatching2LobbyBinAttrInternal, updateMemberId, 8);
AT(SceNpMatching2LobbyBinAttrInternal, data, 12);

SIZE(SceNpMatching2LobbyDataExternal, 64);
AT(SceNpMatching2LobbyDataExternal, next, 0);
AT(SceNpMatching2LobbyDataExternal, serverId, 4);
AT(SceNpMatching2LobbyDataExternal, worldId, 8);
AT(SceNpMatching2LobbyDataExternal, lobbyId, 16);
AT(SceNpMatching2LobbyDataExternal, maxSlot, 24);
AT(SceNpMatching2LobbyDataExternal, curMemberNum, 28);
AT(SceNpMatching2LobbyDataExternal, flagAttr, 32);
AT(SceNpMatching2LobbyDataExternal, lobbySearchableIntAttrExternal, 36);
AT(SceNpMatching2LobbyDataExternal, lobbySearchableIntAttrExternalNum, 40);
AT(SceNpMatching2LobbyDataExternal, lobbySearchableBinAttrExternal, 44);
AT(SceNpMatching2LobbyDataExternal, lobbySearchableBinAttrExternalNum, 48);
AT(SceNpMatching2LobbyDataExternal, lobbyBinAttrExternal, 52);
AT(SceNpMatching2LobbyDataExternal, lobbyBinAttrExternalNum, 56);

SIZE(SceNpMatching2LobbyDataInternal, 48);
AT(SceNpMatching2LobbyDataInternal, serverId, 0);
AT(SceNpMatching2LobbyDataInternal, worldId, 4);
AT(SceNpMatching2LobbyDataInternal, lobbyId, 8);
AT(SceNpMatching2LobbyDataInternal, maxSlot, 16);
AT(SceNpMatching2LobbyDataInternal, memberIdList, 20);
AT(SceNpMatching2LobbyDataInternal, flagAttr, 36);
AT(SceNpMatching2LobbyDataInternal, lobbyBinAttrInternal, 40);
AT(SceNpMatching2LobbyDataInternal, lobbyBinAttrInternalNum, 44);

SIZE(SceNpMatching2LobbyInvitationInfo, 28);
AT(SceNpMatching2LobbyInvitationInfo, castType, 0);
AT(SceNpMatching2LobbyInvitationInfo, dst, 4);
AT(SceNpMatching2LobbyInvitationInfo, srcMember, 8);
AT(SceNpMatching2LobbyInvitationInfo, invitationData, 12);

SIZE(SceNpMatching2LobbyMemberBinAttrInternal, 24);
AT(SceNpMatching2LobbyMemberBinAttrInternal, updateDate, 0);
AT(SceNpMatching2LobbyMemberBinAttrInternal, data, 8);

SIZE(SceNpMatching2LobbyMemberDataInternal, 80);
AT(SceNpMatching2LobbyMemberDataInternal, next, 0);
AT(SceNpMatching2LobbyMemberDataInternal, userInfo, 4);
AT(SceNpMatching2LobbyMemberDataInternal, joinDate, 48);
AT(SceNpMatching2LobbyMemberDataInternal, memberId, 56);
AT(SceNpMatching2LobbyMemberDataInternal, flagAttr, 60);
AT(SceNpMatching2LobbyMemberDataInternal, joinedSessionInfo, 64);
AT(SceNpMatching2LobbyMemberDataInternal, joinedSessionInfoNum, 68);
AT(SceNpMatching2LobbyMemberDataInternal, lobbyMemberBinAttrInternal, 72);
AT(SceNpMatching2LobbyMemberDataInternal, lobbyMemberBinAttrInternalNum, 76);

SIZE(SceNpMatching2LobbyMemberDataInternalUpdateInfo, 64);
AT(SceNpMatching2LobbyMemberDataInternalUpdateInfo, memberId, 0);
AT(SceNpMatching2LobbyMemberDataInternalUpdateInfo, npId, 4);
AT(SceNpMatching2LobbyMemberDataInternalUpdateInfo, flagFilter, 40);
AT(SceNpMatching2LobbyMemberDataInternalUpdateInfo, newFlagAttr, 44);
AT(SceNpMatching2LobbyMemberDataInternalUpdateInfo, newJoinedSessionInfo, 48);
AT(SceNpMatching2LobbyMemberDataInternalUpdateInfo, newJoinedSessionInfoNum, 52);
AT(SceNpMatching2LobbyMemberDataInternalUpdateInfo, newLobbyMemberBinAttrInternal, 56);
AT(SceNpMatching2LobbyMemberDataInternalUpdateInfo, newLobbyMemberBinAttrInternalNum, 60);

SIZE(SceNpMatching2LobbyMemberIdList, 16);
AT(SceNpMatching2LobbyMemberIdList, memberId, 0);
AT(SceNpMatching2LobbyMemberIdList, memberIdNum, 4);
AT(SceNpMatching2LobbyMemberIdList, me, 8);

SIZE(SceNpMatching2LobbyMemberUpdateInfo, 28);
AT(SceNpMatching2LobbyMemberUpdateInfo, lobbyMemberDataInternal, 0);
AT(SceNpMatching2LobbyMemberUpdateInfo, eventCause, 4);
AT(SceNpMatching2LobbyMemberUpdateInfo, optData, 8);

SIZE(SceNpMatching2LobbyMessageInfo, 20);
AT(SceNpMatching2LobbyMessageInfo, filtered, 0);
AT(SceNpMatching2LobbyMessageInfo, castType, 1);
AT(SceNpMatching2LobbyMessageInfo, dst, 4);
AT(SceNpMatching2LobbyMessageInfo, srcMember, 8);
AT(SceNpMatching2LobbyMessageInfo, msg, 12);
AT(SceNpMatching2LobbyMessageInfo, msgLen, 16);

SIZE(SceNpMatching2LobbyUpdateInfo, 8);
AT(SceNpMatching2LobbyUpdateInfo, eventCause, 0);
AT(SceNpMatching2LobbyUpdateInfo, errorCode, 4);

SIZE(SceNpMatching2RoomBinAttrInternal, 24);
AT(SceNpMatching2RoomBinAttrInternal, updateDate, 0);
AT(SceNpMatching2RoomBinAttrInternal, updateMemberId, 8);
AT(SceNpMatching2RoomBinAttrInternal, data, 12);

SIZE(SceNpMatching2RoomDataInternal, 72);
AT(SceNpMatching2RoomDataInternal, serverId, 0);
AT(SceNpMatching2RoomDataInternal, worldId, 4);
AT(SceNpMatching2RoomDataInternal, lobbyId, 8);
AT(SceNpMatching2RoomDataInternal, roomId, 16);
AT(SceNpMatching2RoomDataInternal, passwordSlotMask, 24);
AT(SceNpMatching2RoomDataInternal, maxSlot, 32);
AT(SceNpMatching2RoomDataInternal, roomGroup, 52);
AT(SceNpMatching2RoomDataInternal, roomGroupNum, 56);
AT(SceNpMatching2RoomDataInternal, flagAttr, 60);
AT(SceNpMatching2RoomDataInternal, roomBinAttrInternal, 64);
AT(SceNpMatching2RoomDataInternal, roomBinAttrInternalNum, 68);
AT(SceNpMatching2RoomDataInternal, memberList, 36);
AT(SceNpMatching2RoomDataInternal, members, 36);
AT(SceNpMatching2RoomDataInternal, membersNum, 40);
AT(SceNpMatching2RoomDataInternal, me, 44);
AT(SceNpMatching2RoomDataInternal, owner, 48);
POINTEE(SceNpMatching2RoomDataInternal, roomBinAttrInternal, 24);

SIZE(SceNpMatching2RoomDataInternalUpdateInfo, 36);
AT(SceNpMatching2RoomDataInternalUpdateInfo, newRoomDataInternal, 0);
AT(SceNpMatching2RoomDataInternalUpdateInfo, newFlagAttr, 4);
AT(SceNpMatching2RoomDataInternalUpdateInfo, prevFlagAttr, 8);
AT(SceNpMatching2RoomDataInternalUpdateInfo, newRoomPasswordSlotMask, 12);
AT(SceNpMatching2RoomDataInternalUpdateInfo, prevRoomPasswordSlotMask, 16);
AT(SceNpMatching2RoomDataInternalUpdateInfo, newRoomGroup, 20);
AT(SceNpMatching2RoomDataInternalUpdateInfo, newRoomGroupNum, 24);
AT(SceNpMatching2RoomDataInternalUpdateInfo, newRoomBinAttrInternal, 28);
AT(SceNpMatching2RoomDataInternalUpdateInfo, newRoomBinAttrInternalNum, 32);
ELEMENTS(SceNpMatching2RoomDataInternalUpdateInfo, newRoomGroup, 20);
ELEMENTS(SceNpMatching2RoomDataInternalUpdateInfo, newRoomBinAttrInternal, 24);

SIZE(SceNpMatching2RoomGroupConfig, 16);
AT(SceNpMatching2RoomGroupConfig, slotNum, 0);
AT(SceNpMatching2RoomGroupConfig, withLabel, 4);
AT(SceNpMatching2RoomGroupConfig, label, 5);
AT(SceNpMatching2RoomGroupConfig, withPassword, 13);

SIZE(SceNpMatching2RoomGroupPasswordConfig, 3);
AT(SceNpMatching2RoomGroupPasswordConfig, groupId, 0);
AT(SceNpMatching2RoomGroupPasswordConfig, withPassword, 1);

SIZE(SceNpMatching2RoomMemberBinAttrInternal, 24);
AT(SceNpMatching2RoomMemberBinAttrInternal, updateDate, 0);
AT(SceNpMatching2RoomMemberBinAttrInternal, data, 8);

SIZE(SceNpMatching2RoomMemberDataExternal, 64);
AT(SceNpMatching2RoomMemberDataExternal, next, 0);
AT(SceNpMatching2RoomMemberDataExternal, userInfo, 4);
AT(SceNpMatching2RoomMemberDataExternal, joinDate, 48);
AT(SceNpMatching2RoomMemberDataExternal, role, 56);

SIZE(SceNpMatching2RoomMemberDataInternal, 80);
AT(SceNpMatching2RoomMemberDataInternal, next, 0);
AT(SceNpMatching2RoomMemberDataInternal, userInfo, 4);
AT(SceNpMatching2RoomMemberDataInternal, joinDate, 48);
AT(SceNpMatching2RoomMemberDataInternal, memberId, 56);
AT(SceNpMatching2RoomMemberDataInternal, teamId, 58);
AT(SceNpMatching2RoomMemberDataInternal, roomGroup, 60);
AT(SceNpMatching2RoomMemberDataInternal, natType, 64);
AT(SceNpMatching2RoomMemberDataInternal, flagAttr, 68);
AT(SceNpMatching2RoomMemberDataInternal, roomMemberBinAttrInternal, 72);
AT(SceNpMatching2RoomMemberDataInternal, roomMemberBinAttrInternalNum, 76);
POINTEE(SceNpMatching2RoomMemberDataInternal, roomMemberBinAttrInternal, 24);

SIZE(SceNpMatching2RoomMemberDataInternalList, 16);
AT(SceNpMatching2RoomMemberDataInternalList, members, 0);
AT(SceNpMatching2RoomMemberDataInternalList, membersNum, 4);
AT(SceNpMatching2RoomMemberDataInternalList, me, 8);
AT(SceNpMatching2RoomMemberDataInternalList, owner, 12);

SIZE(SceNpMatching2RoomMemberDataInternalUpdateInfo, 24);
AT(SceNpMatching2RoomMemberDataInternalUpdateInfo, newRoomMemberDataInternal, 0);
AT(SceNpMatching2RoomMemberDataInternalUpdateInfo, newFlagAttr, 4);
AT(SceNpMatching2RoomMemberDataInternalUpdateInfo, prevFlagAttr, 8);
AT(SceNpMatching2RoomMemberDataInternalUpdateInfo, newTeamId, 12);
AT(SceNpMatching2RoomMemberDataInternalUpdateInfo, newRoomMemberBinAttrInternal, 16);
AT(SceNpMatching2RoomMemberDataInternalUpdateInfo, newRoomMemberBinAttrInternalNum, 20);
ELEMENTS(SceNpMatching2RoomMemberDataInternalUpdateInfo, newRoomMemberBinAttrInternal, 24);

SIZE(SceNpMatching2RoomMemberUpdateInfo, 28);
AT(SceNpMatching2RoomMemberUpdateInfo, roomMemberDataInternal, 0);
AT(SceNpMatching2RoomMemberUpdateInfo, eventCause, 4);
AT(SceNpMatching2RoomMemberUpdateInfo, optData, 8);

SIZE(SceNpMatching2RoomMessageInfo, 20);
AT(SceNpMatching2RoomMessageInfo, filtered, 0);
AT(SceNpMatching2RoomMessageInfo, castType, 1);
AT(SceNpMatching2RoomMessageInfo, dst, 4);
AT(SceNpMatching2RoomMessageInfo, srcMember, 8);
AT(SceNpMatching2RoomMessageInfo, msg, 12);
AT(SceNpMatching2RoomMessageInfo, msgLen, 16);

SIZE(SceNpMatching2RoomOwnerUpdateInfo, 32);
AT(SceNpMatching2RoomOwnerUpdateInfo, prevOwner, 0);
AT(SceNpMatching2RoomOwnerUpdateInfo, newOwner, 2);
AT(SceNpMatching2RoomOwnerUpdateInfo, eventCause, 4);
AT(SceNpMatching2RoomOwnerUpdateInfo, roomPassword, 8);
AT(SceNpMatching2RoomOwnerUpdateInfo, optData, 12);

SIZE(SceNpMatching2RoomUpdateInfo, 28);
AT(SceNpMatching2RoomUpdateInfo, eventCause, 0);
AT(SceNpMatching2RoomUpdateInfo, errorCode, 4);
AT(SceNpMatching2RoomUpdateInfo, optData, 8);

SIZE(SceNpMatching2SearchRoomRequest, 56);
AT(SceNpMatching2SearchRoomRequest, option, 0);
AT(SceNpMatching2SearchRoomRequest, worldId, 4);
AT(SceNpMatching2SearchRoomRequest, lobbyId, 8);
AT(SceNpMatching2SearchRoomRequest, rangeFilter, 16);
AT(SceNpMatching2SearchRoomRequest, flagFilter, 24);
AT(SceNpMatching2SearchRoomRequest, flagAttr, 28);
AT(SceNpMatching2SearchRoomRequest, intFilter, 32);
AT(SceNpMatching2SearchRoomRequest, intFilterNum, 36);
AT(SceNpMatching2SearchRoomRequest, binFilter, 40);
AT(SceNpMatching2SearchRoomRequest, binFilterNum, 44);
AT(SceNpMatching2SearchRoomRequest, attrId, 48);
AT(SceNpMatching2SearchRoomRequest, attrIdNum, 52);
POINTEE(SceNpMatching2SearchRoomRequest, binFilter, 16);
POINTEE(SceNpMatching2SearchRoomRequest, intFilter, 12);

SIZE(SceNpMatching2SetRoomDataInternalRequest, 48);
AT(SceNpMatching2SetRoomDataInternalRequest, roomId, 0);
AT(SceNpMatching2SetRoomDataInternalRequest, flagFilter, 8);
AT(SceNpMatching2SetRoomDataInternalRequest, flagAttr, 12);
AT(SceNpMatching2SetRoomDataInternalRequest, roomBinAttrInternal, 16);
AT(SceNpMatching2SetRoomDataInternalRequest, roomBinAttrInternalNum, 20);
AT(SceNpMatching2SetRoomDataInternalRequest, passwordConfig, 24);
AT(SceNpMatching2SetRoomDataInternalRequest, passwordConfigNum, 28);
AT(SceNpMatching2SetRoomDataInternalRequest, passwordSlotMask, 32);
AT(SceNpMatching2SetRoomDataInternalRequest, ownerPrivilegeRank, 36);
AT(SceNpMatching2SetRoomDataInternalRequest, ownerPrivilegeRankNum, 40);
POINTEE(SceNpMatching2SetRoomDataInternalRequest, passwordConfig, 3);

SIZE(SceNpMatching2SignalingOptParamUpdateInfo, 8);
AT(SceNpMatching2SignalingOptParamUpdateInfo, newSignalingOptParam, 0);
