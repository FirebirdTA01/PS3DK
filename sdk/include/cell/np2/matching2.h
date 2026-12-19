#ifndef __PS3DK_CELL_NP2_MATCHING2_H__
#define __PS3DK_CELL_NP2_MATCHING2_H__

#include <cell/np/common.h>
#include <cell/np/signaling.h>
#include <cell/rtc.h>
#include <netinet/in.h>
#include <stdbool.h>
#include <stdint.h>

#ifdef __PPU__
#include <ppu-types.h>   /* ATTRIBUTE_PRXPTR */
#else
#ifndef ATTRIBUTE_PRXPTR
#define ATTRIBUTE_PRXPTR
#endif
#endif

#ifdef __cplusplus
extern "C" {
#endif

#define SCE_NP_MATCHING2_ERROR_OUT_OF_MEMORY               0x80022301
#define SCE_NP_MATCHING2_ERROR_ALREADY_INITIALIZED         0x80022302
#define SCE_NP_MATCHING2_ERROR_NOT_INITIALIZED             0x80022303
#define SCE_NP_MATCHING2_ERROR_CONTEXT_MAX                 0x80022304
#define SCE_NP_MATCHING2_ERROR_CONTEXT_ALREADY_EXISTS      0x80022305
#define SCE_NP_MATCHING2_ERROR_CONTEXT_NOT_FOUND           0x80022306
#define SCE_NP_MATCHING2_ERROR_CONTEXT_ALREADY_STARTED     0x80022307
#define SCE_NP_MATCHING2_ERROR_CONTEXT_NOT_STARTED         0x80022308
#define SCE_NP_MATCHING2_ERROR_SERVER_NOT_FOUND            0x80022309
#define SCE_NP_MATCHING2_ERROR_INVALID_ARGUMENT            0x8002230a
#define SCE_NP_MATCHING2_ERROR_INVALID_CONTEXT_ID          0x8002230b
#define SCE_NP_MATCHING2_ERROR_INVALID_SERVER_ID           0x8002230c
#define SCE_NP_MATCHING2_ERROR_INVALID_WORLD_ID            0x8002230d
#define SCE_NP_MATCHING2_ERROR_INVALID_LOBBY_ID            0x8002230e
#define SCE_NP_MATCHING2_ERROR_INVALID_ROOM_ID             0x8002230f
#define SCE_NP_MATCHING2_ERROR_INVALID_MEMBER_ID           0x80022310
#define SCE_NP_MATCHING2_ERROR_INVALID_ATTRIBUTE_ID        0x80022311
#define SCE_NP_MATCHING2_ERROR_INVALID_CASTTYPE            0x80022312
#define SCE_NP_MATCHING2_ERROR_INVALID_SORT_METHOD         0x80022313
#define SCE_NP_MATCHING2_ERROR_INVALID_MAX_SLOT            0x80022314
#define SCE_NP_MATCHING2_ERROR_INVALID_MATCHING_SPACE      0x80022316
#define SCE_NP_MATCHING2_ERROR_INVALID_BLOCK_KICK_FLAG     0x80022318
#define SCE_NP_MATCHING2_ERROR_INVALID_MESSAGE_TARGET      0x80022319
#define SCE_NP_MATCHING2_ERROR_RANGE_FILTER_MAX            0x8002231a
#define SCE_NP_MATCHING2_ERROR_INSUFFICIENT_BUFFER         0x8002231b
#define SCE_NP_MATCHING2_ERROR_DESTINATION_DISAPPEARED     0x8002231c
#define SCE_NP_MATCHING2_ERROR_REQUEST_TIMEOUT             0x8002231d
#define SCE_NP_MATCHING2_ERROR_INVALID_ALIGNMENT           0x8002231e
#define SCE_NP_MATCHING2_ERROR_REQUEST_CB_QUEUE_OVERFLOW   0x8002231f
#define SCE_NP_MATCHING2_ERROR_EVENT_CB_QUEUE_OVERFLOW     0x80022320
#define SCE_NP_MATCHING2_ERROR_MSG_CB_QUEUE_OVERFLOW       0x80022321
#define SCE_NP_MATCHING2_ERROR_CONNECTION_CLOSED_BY_SERVER 0x80022322
#define SCE_NP_MATCHING2_ERROR_SSL_VERIFY_FAILED           0x80022323
#define SCE_NP_MATCHING2_ERROR_SSL_HANDSHAKE               0x80022324
#define SCE_NP_MATCHING2_ERROR_SSL_SEND                    0x80022325
#define SCE_NP_MATCHING2_ERROR_SSL_RECV                    0x80022326
#define SCE_NP_MATCHING2_ERROR_JOINED_SESSION_MAX          0x80022327
#define SCE_NP_MATCHING2_ERROR_ALREADY_JOINED              0x80022328
#define SCE_NP_MATCHING2_ERROR_INVALID_SESSION_TYPE        0x80022329
#define SCE_NP_MATCHING2_ERROR_CLAN_LOBBY_NOT_EXIST        0x8002232a
#define SCE_NP_MATCHING2_ERROR_NP_SIGNED_OUT               0x8002232b
#define SCE_NP_MATCHING2_ERROR_CONTEXT_UNAVAILABLE         0x8002232c
#define SCE_NP_MATCHING2_ERROR_SERVER_NOT_AVAILABLE        0x8002232d
#define SCE_NP_MATCHING2_ERROR_NOT_ALLOWED                 0x8002232e
#define SCE_NP_MATCHING2_ERROR_ABORTED                     0x8002232f
#define SCE_NP_MATCHING2_ERROR_REQUEST_NOT_FOUND           0x80022330
#define SCE_NP_MATCHING2_ERROR_SESSION_DESTROYED           0x80022331
#define SCE_NP_MATCHING2_ERROR_CONTEXT_STOPPED             0x80022332
#define SCE_NP_MATCHING2_ERROR_INVALID_REQUEST_PARAMETER   0x80022333
#define SCE_NP_MATCHING2_ERROR_NOT_NP_SIGN_IN              0x80022334
#define SCE_NP_MATCHING2_ERROR_ROOM_NOT_FOUND              0x80022335
#define SCE_NP_MATCHING2_ERROR_ROOM_MEMBER_NOT_FOUND       0x80022336
#define SCE_NP_MATCHING2_ERROR_LOBBY_NOT_FOUND             0x80022337
#define SCE_NP_MATCHING2_ERROR_LOBBY_MEMBER_NOT_FOUND      0x80022338
#define SCE_NP_MATCHING2_ERROR_EVENT_DATA_NOT_FOUND        0x80022339
#define SCE_NP_MATCHING2_ERROR_KEEPALIVE_TIMEOUT           0x8002233a
#define SCE_NP_MATCHING2_ERROR_TIMEOUT_TOO_SHORT           0x8002233b
#define SCE_NP_MATCHING2_ERROR_TIMEDOUT                    0x8002233c
#define SCE_NP_MATCHING2_ERROR_CREATE_HEAP                 0x8002233d
#define SCE_NP_MATCHING2_ERROR_INVALID_ATTRIBUTE_SIZE      0x8002233e
#define SCE_NP_MATCHING2_ERROR_CANNOT_ABORT                0x8002233f
#define SCE_NP_MATCHING2_RESOLVER_ERROR_NO_DNS_SERVER      0x800223a2
#define SCE_NP_MATCHING2_RESOLVER_ERROR_INVALID_PACKET     0x800223ad
#define SCE_NP_MATCHING2_RESOLVER_ERROR_TIMEOUT            0x800223b0
#define SCE_NP_MATCHING2_RESOLVER_ERROR_NO_RECORD          0x800223b1
#define SCE_NP_MATCHING2_RESOLVER_ERROR_RES_PACKET_FORMAT  0x800223b2
#define SCE_NP_MATCHING2_RESOLVER_ERROR_RES_SERVER_FAILURE 0x800223b3
#define SCE_NP_MATCHING2_RESOLVER_ERROR_NO_HOST            0x800223b4
#define SCE_NP_MATCHING2_RESOLVER_ERROR_RESP_TRUNCATED     0x800223bc
#define SCE_NP_MATCHING2_SERVER_ERROR_BAD_REQUEST          0x80022b01
#define SCE_NP_MATCHING2_SERVER_ERROR_SERVICE_UNAVAILABLE  0x80022b02
#define SCE_NP_MATCHING2_SERVER_ERROR_BUSY                 0x80022b03
#define SCE_NP_MATCHING2_SERVER_ERROR_INTERNAL_SERVER_ERROR 0x80022b05
#define SCE_NP_MATCHING2_SERVER_ERROR_FORBIDDEN            0x80022b07
#define SCE_NP_MATCHING2_SERVER_ERROR_NO_SUCH_WORLD        0x80022b11
#define SCE_NP_MATCHING2_SERVER_ERROR_NO_SUCH_LOBBY        0x80022b12
#define SCE_NP_MATCHING2_SERVER_ERROR_NO_SUCH_ROOM         0x80022b13
#define SCE_NP_MATCHING2_SERVER_ERROR_LOBBY_FULL           0x80022b18
#define SCE_NP_MATCHING2_SERVER_ERROR_ROOM_FULL            0x80022b19
#define SCE_NP_MATCHING2_SERVER_ERROR_ALREADY_JOINED       0x80022b30

#define SCE_NP_MATCHING2_SESSION_PASSWORD_SIZE 8
#define SCE_NP_MATCHING2_PRESENCE_OPTION_DATA_SIZE 16
#define SCE_NP_MATCHING2_GROUP_LABEL_SIZE 8
#define SCE_NP_MATCHING2_TITLE_PASSPHRASE_SIZE 128
#define SCE_NP_MATCHING2_ROOM_MAX_SLOT 64
#define SCE_NP_MATCHING2_LOBBY_MAX_SLOT 256
#define SCE_NP_MATCHING2_CHAT_MSG_MAX_SIZE 1024
#define SCE_NP_MATCHING2_BIN_MSG_MAX_SIZE 1024

#define SCE_NP_MATCHING2_OPERATOR_EQ 1
#define SCE_NP_MATCHING2_OPERATOR_NE 2
#define SCE_NP_MATCHING2_OPERATOR_LT 3
#define SCE_NP_MATCHING2_OPERATOR_LE 4
#define SCE_NP_MATCHING2_OPERATOR_GT 5
#define SCE_NP_MATCHING2_OPERATOR_GE 6
#define SCE_NP_MATCHING2_CASTTYPE_BROADCAST 1
#define SCE_NP_MATCHING2_CASTTYPE_UNICAST 2
#define SCE_NP_MATCHING2_CASTTYPE_MULTICAST 3
#define SCE_NP_MATCHING2_SESSION_TYPE_LOBBY 1
#define SCE_NP_MATCHING2_SESSION_TYPE_ROOM 2
#define SCE_NP_MATCHING2_SIGNALING_TYPE_NONE 0
#define SCE_NP_MATCHING2_SIGNALING_TYPE_MESH 1
#define SCE_NP_MATCHING2_SIGNALING_TYPE_STAR 2
#define SCE_NP_MATCHING2_SIGNALING_FLAG_MANUAL_MODE 0x01
#define SCE_NP_MATCHING2_ROLE_MEMBER 1
#define SCE_NP_MATCHING2_ROLE_OWNER 2
#define SCE_NP_MATCHING2_BLOCKKICKFLAG_OK 0
#define SCE_NP_MATCHING2_BLOCKKICKFLAG_NG 1
#define SCE_NP_MATCHING2_SORT_METHOD_JOIN_DATE 0
#define SCE_NP_MATCHING2_SORT_METHOD_SLOT_NUMBER 1

/* ---- constants ---------------------------------------------------- */

/* Context events, for SceNpMatching2ContextCallback */
#define SCE_NP_MATCHING2_CONTEXT_EVENT_StartOver 0x6f01
#define SCE_NP_MATCHING2_CONTEXT_EVENT_Start     0x6f02
#define SCE_NP_MATCHING2_CONTEXT_EVENT_Stop      0x6f03

/* Request events, for SceNpMatching2RequestCallback */
#define SCE_NP_MATCHING2_REQUEST_EVENT_GetServerInfo                  0x0001
#define SCE_NP_MATCHING2_REQUEST_EVENT_GetWorldInfoList               0x0002
#define SCE_NP_MATCHING2_REQUEST_EVENT_GetRoomMemberDataExternalList  0x0003
#define SCE_NP_MATCHING2_REQUEST_EVENT_SetRoomDataExternal            0x0004
#define SCE_NP_MATCHING2_REQUEST_EVENT_GetRoomDataExternalList        0x0005
#define SCE_NP_MATCHING2_REQUEST_EVENT_GetLobbyInfoList               0x0006
#define SCE_NP_MATCHING2_REQUEST_EVENT_SetUserInfo                    0x0007
#define SCE_NP_MATCHING2_REQUEST_EVENT_GetUserInfoList                0x0008
#define SCE_NP_MATCHING2_REQUEST_EVENT_CreateServerContext            0x0009
#define SCE_NP_MATCHING2_REQUEST_EVENT_DeleteServerContext            0x000a
#define SCE_NP_MATCHING2_REQUEST_EVENT_CreateJoinRoom                 0x0101
#define SCE_NP_MATCHING2_REQUEST_EVENT_JoinRoom                       0x0102
#define SCE_NP_MATCHING2_REQUEST_EVENT_LeaveRoom                      0x0103
#define SCE_NP_MATCHING2_REQUEST_EVENT_GrantRoomOwner                 0x0104
#define SCE_NP_MATCHING2_REQUEST_EVENT_KickoutRoomMember              0x0105
#define SCE_NP_MATCHING2_REQUEST_EVENT_SearchRoom                     0x0106
#define SCE_NP_MATCHING2_REQUEST_EVENT_SendRoomChatMessage            0x0107
#define SCE_NP_MATCHING2_REQUEST_EVENT_SendRoomMessage                0x0108
#define SCE_NP_MATCHING2_REQUEST_EVENT_SetRoomDataInternal            0x0109
#define SCE_NP_MATCHING2_REQUEST_EVENT_GetRoomDataInternal            0x010a
#define SCE_NP_MATCHING2_REQUEST_EVENT_SetRoomMemberDataInternal      0x010b
#define SCE_NP_MATCHING2_REQUEST_EVENT_GetRoomMemberDataInternal      0x010c
#define SCE_NP_MATCHING2_REQUEST_EVENT_SetSignalingOptParam           0x010d
#define SCE_NP_MATCHING2_REQUEST_EVENT_JoinLobby                      0x0201
#define SCE_NP_MATCHING2_REQUEST_EVENT_LeaveLobby                     0x0202
#define SCE_NP_MATCHING2_REQUEST_EVENT_SendLobbyChatMessage           0x0203
#define SCE_NP_MATCHING2_REQUEST_EVENT_SendLobbyInvitation            0x0204
#define SCE_NP_MATCHING2_REQUEST_EVENT_SetLobbyMemberDataInternal     0x0205
#define SCE_NP_MATCHING2_REQUEST_EVENT_GetLobbyMemberDataInternal     0x0206
#define SCE_NP_MATCHING2_REQUEST_EVENT_GetLobbyMemberDataInternalList 0x0207
#define SCE_NP_MATCHING2_REQUEST_EVENT_SignalingGetPingInfo           0x0e01

/* Room events, for SceNpMatching2RoomEventCallback */
#define SCE_NP_MATCHING2_ROOM_EVENT_MemberJoined                  0x1101
#define SCE_NP_MATCHING2_ROOM_EVENT_MemberLeft                    0x1102
#define SCE_NP_MATCHING2_ROOM_EVENT_Kickedout                     0x1103
#define SCE_NP_MATCHING2_ROOM_EVENT_RoomDestroyed                 0x1104
#define SCE_NP_MATCHING2_ROOM_EVENT_RoomOwnerChanged              0x1105
#define SCE_NP_MATCHING2_ROOM_EVENT_UpdatedRoomDataInternal       0x1106
#define SCE_NP_MATCHING2_ROOM_EVENT_UpdatedRoomMemberDataInternal 0x1107
#define SCE_NP_MATCHING2_ROOM_EVENT_UpdatedSignalingOptParam      0x1108

/* Room messages, for SceNpMatching2RoomMessageCallback */
#define SCE_NP_MATCHING2_ROOM_MSG_EVENT_ChatMessage 0x2101
#define SCE_NP_MATCHING2_ROOM_MSG_EVENT_Message     0x2102

/* Lobby events, for SceNpMatching2LobbyEventCallback */
#define SCE_NP_MATCHING2_LOBBY_EVENT_MemberJoined                   0x3201
#define SCE_NP_MATCHING2_LOBBY_EVENT_MemberLeft                     0x3202
#define SCE_NP_MATCHING2_LOBBY_EVENT_LobbyDestroyed                 0x3203
#define SCE_NP_MATCHING2_LOBBY_EVENT_UpdatedLobbyMemberDataInternal 0x3204

/* Lobby messages, for SceNpMatching2LobbyMessageCallback */
#define SCE_NP_MATCHING2_LOBBY_MSG_EVENT_ChatMessage 0x4201
#define SCE_NP_MATCHING2_LOBBY_MSG_EVENT_Invitation  0x4202

/* SceNpMatching2EventCause */
#define SCE_NP_MATCHING2_EVENT_CAUSE_LEAVE_ACTION       1
#define SCE_NP_MATCHING2_EVENT_CAUSE_KICKOUT_ACTION     2
#define SCE_NP_MATCHING2_EVENT_CAUSE_GRANT_OWNER_ACTION 3
#define SCE_NP_MATCHING2_EVENT_CAUSE_SERVER_OPERATION   4
#define SCE_NP_MATCHING2_EVENT_CAUSE_MEMBER_DISAPPEARED 5
#define SCE_NP_MATCHING2_EVENT_CAUSE_SERVER_INTERNAL    6
#define SCE_NP_MATCHING2_EVENT_CAUSE_CONNECTION_ERROR   7
#define SCE_NP_MATCHING2_EVENT_CAUSE_NP_SIGNED_OUT      8
#define SCE_NP_MATCHING2_EVENT_CAUSE_SYSTEM_ERROR       9
#define SCE_NP_MATCHING2_EVENT_CAUSE_CONTEXT_ERROR      10
#define SCE_NP_MATCHING2_EVENT_CAUSE_CONTEXT_ACTION     11

/* Largest event data of each kind, in bytes */
#define SCE_NP_MATCHING2_EVENT_DATA_MAX_SIZE_CreateJoinRoom                      1304
#define SCE_NP_MATCHING2_EVENT_DATA_MAX_SIZE_GetLobbyInfoList                    1296
#define SCE_NP_MATCHING2_EVENT_DATA_MAX_SIZE_GetLobbyMemberDataInternal          672
#define SCE_NP_MATCHING2_EVENT_DATA_MAX_SIZE_GetLobbyMemberDataInternalList      42760
#define SCE_NP_MATCHING2_EVENT_DATA_MAX_SIZE_GetLobbyMemberDataInternalList_NoEx 20488
#define SCE_NP_MATCHING2_EVENT_DATA_MAX_SIZE_GetRoomDataExternalList             25768
#define SCE_NP_MATCHING2_EVENT_DATA_MAX_SIZE_GetRoomDataInternal                 24488
#define SCE_NP_MATCHING2_EVENT_DATA_MAX_SIZE_GetRoomMemberDataExternalList       15624
#define SCE_NP_MATCHING2_EVENT_DATA_MAX_SIZE_GetRoomMemberDataInternal           372
#define SCE_NP_MATCHING2_EVENT_DATA_MAX_SIZE_GetServerInfo                       4
#define SCE_NP_MATCHING2_EVENT_DATA_MAX_SIZE_GetUserInfoList                     17604
#define SCE_NP_MATCHING2_EVENT_DATA_MAX_SIZE_GetWorldInfoList                    3848
#define SCE_NP_MATCHING2_EVENT_DATA_MAX_SIZE_JoinLobby                           1124
#define SCE_NP_MATCHING2_EVENT_DATA_MAX_SIZE_JoinRoom                            24488
#define SCE_NP_MATCHING2_EVENT_DATA_MAX_SIZE_LobbyInvitationInfo                 870
#define SCE_NP_MATCHING2_EVENT_DATA_MAX_SIZE_LobbyMemberDataInternalUpdateInfo   472
#define SCE_NP_MATCHING2_EVENT_DATA_MAX_SIZE_LobbyMemberUpdateInfo               696
#define SCE_NP_MATCHING2_EVENT_DATA_MAX_SIZE_LobbyMessageInfo                    1790
#define SCE_NP_MATCHING2_EVENT_DATA_MAX_SIZE_LobbyUpdateInfo                     8
#define SCE_NP_MATCHING2_EVENT_DATA_MAX_SIZE_RoomDataInternalUpdateInfo          25404
#define SCE_NP_MATCHING2_EVENT_DATA_MAX_SIZE_RoomMemberDataInternalUpdateInfo    493
#define SCE_NP_MATCHING2_EVENT_DATA_MAX_SIZE_RoomMemberUpdateInfo                396
#define SCE_NP_MATCHING2_EVENT_DATA_MAX_SIZE_RoomMessageInfo                     1407
#define SCE_NP_MATCHING2_EVENT_DATA_MAX_SIZE_RoomOwnerUpdateInfo                 40
#define SCE_NP_MATCHING2_EVENT_DATA_MAX_SIZE_RoomUpdateInfo                      28
#define SCE_NP_MATCHING2_EVENT_DATA_MAX_SIZE_SearchRoom                          25776
#define SCE_NP_MATCHING2_EVENT_DATA_MAX_SIZE_SendLobbyChatMessage                1
#define SCE_NP_MATCHING2_EVENT_DATA_MAX_SIZE_SendRoomChatMessage                 1
#define SCE_NP_MATCHING2_EVENT_DATA_MAX_SIZE_SignalingGetPingInfo                40
#define SCE_NP_MATCHING2_EVENT_DATA_MAX_SIZE_SignalingOptParamUpdateInfo         8

/* Largest size of one record with everything it points to, in bytes */
#define SCE_NP_MATCHING2_MAX_SIZE_LobbyMemberDataInternal                668
#define SCE_NP_MATCHING2_MAX_SIZE_LobbyMemberDataInternal_NoExtendedData 80
#define SCE_NP_MATCHING2_MAX_SIZE_RoomDataExternal                       1288
#define SCE_NP_MATCHING2_MAX_SIZE_RoomMemberDataInternal                 368
#define SCE_NP_MATCHING2_MAX_SIZE_UserInfo                               704

/* Options */
#define SCE_NP_MATCHING2_SEARCH_ROOM_OPTION_WITH_NPID              0x01
#define SCE_NP_MATCHING2_SEND_MSG_OPTION_WITH_NPID                 0x01
#define SCE_NP_MATCHING2_CONTEXT_OPTION_USE_ONLINENAME             0x01
#define SCE_NP_MATCHING2_GET_USER_INFO_LIST_OPTION_WITH_ONLINENAME 0x01
#define SCE_NP_MATCHING2_CONTEXT_OPTION_USE_AVATARURL              0x02
#define SCE_NP_MATCHING2_GET_USER_INFO_LIST_OPTION_WITH_AVATARURL  0x02
#define SCE_NP_MATCHING2_SEARCH_ROOM_OPTION_WITH_ONLINENAME        0x02
#define SCE_NP_MATCHING2_SEND_MSG_OPTION_WITH_ONLINENAME           0x02
#define SCE_NP_MATCHING2_SEARCH_ROOM_OPTION_WITH_AVATARURL         0x04
#define SCE_NP_MATCHING2_SEND_MSG_OPTION_WITH_AVATARURL            0x04
#define SCE_NP_MATCHING2_SEARCH_ROOM_OPTION_NAT_TYPE_FILTER        0x08
#define SCE_NP_MATCHING2_SEARCH_ROOM_OPTION_RANDOM                 0x10

/* Room flags */
#define SCE_NP_MATCHING2_ROOM_FLAG_ATTR_HIDDEN                  0x10000000
#define SCE_NP_MATCHING2_ROOM_FLAG_ATTR_PROHIBITIVE_MODE        0x02000000
#define SCE_NP_MATCHING2_ROOM_FLAG_ATTR_NAT_TYPE_RESTRICTION    0x04000000
#define SCE_NP_MATCHING2_ROOM_FLAG_ATTR_GLOBAL_SEARCH_AVAILABLE 0x08000000
#define SCE_NP_MATCHING2_ROOM_FLAG_ATTR_FULL                    0x20000000
#define SCE_NP_MATCHING2_ROOM_FLAG_ATTR_CLOSED                  0x40000000
#define SCE_NP_MATCHING2_ROOM_FLAG_ATTR_OWNER_AUTO_GRANT        0x80000000

/* Room member flags */
#define SCE_NP_MATCHING2_ROOMMEMBER_FLAG_ATTR_OWNER 0x80000000

/* Lobby flags */
#define SCE_NP_MATCHING2_LOBBY_FLAG_ATTR_MEMBER_NOTIFICATION 0x20000000
#define SCE_NP_MATCHING2_LOBBY_FLAG_ATTR_CLAN                0x40000000
#define SCE_NP_MATCHING2_LOBBY_FLAG_ATTR_PERMANENT           0x80000000

/* Lobby member flags */
#define SCE_NP_MATCHING2_LOBBYMEMBER_FLAG_ATTR_OWNER 0x80000000

/* Attribute IDs, counts and sizes */
#define SCE_NP_MATCHING2_LOBBYMEMBER_BIN_ATTR_INTERNAL_1_ID         0x0039
#define SCE_NP_MATCHING2_LOBBYMEMBER_BIN_ATTR_INTERNAL_MAX_SIZE     64
#define SCE_NP_MATCHING2_LOBBY_BIN_ATTR_INTERNAL_1_ID               0x0037
#define SCE_NP_MATCHING2_LOBBY_BIN_ATTR_INTERNAL_2_ID               0x0038
#define SCE_NP_MATCHING2_LOBBY_BIN_ATTR_INTERNAL_MAX_SIZE           256
#define SCE_NP_MATCHING2_ROOMMEMBER_BIN_ATTR_INTERNAL_1_ID          0x0059
#define SCE_NP_MATCHING2_ROOMMEMBER_BIN_ATTR_INTERNAL_MAX_SIZE      64
#define SCE_NP_MATCHING2_ROOM_BIN_ATTR_EXTERNAL_1_ID                0x0055
#define SCE_NP_MATCHING2_ROOM_BIN_ATTR_EXTERNAL_2_ID                0x0056
#define SCE_NP_MATCHING2_ROOM_BIN_ATTR_EXTERNAL_MAX_SIZE            256
#define SCE_NP_MATCHING2_ROOM_BIN_ATTR_INTERNAL_1_ID                0x0057
#define SCE_NP_MATCHING2_ROOM_BIN_ATTR_INTERNAL_2_ID                0x0058
#define SCE_NP_MATCHING2_ROOM_BIN_ATTR_INTERNAL_MAX_SIZE            256
#define SCE_NP_MATCHING2_ROOM_SEARCHABLE_BIN_ATTR_EXTERNAL_1_ID     0x0054
#define SCE_NP_MATCHING2_ROOM_SEARCHABLE_BIN_ATTR_EXTERNAL_MAX_SIZE 64
#define SCE_NP_MATCHING2_ROOM_SEARCHABLE_INT_ATTR_EXTERNAL_1_ID     0x004c
#define SCE_NP_MATCHING2_ROOM_SEARCHABLE_INT_ATTR_EXTERNAL_2_ID     0x004d
#define SCE_NP_MATCHING2_ROOM_SEARCHABLE_INT_ATTR_EXTERNAL_3_ID     0x004e
#define SCE_NP_MATCHING2_ROOM_SEARCHABLE_INT_ATTR_EXTERNAL_4_ID     0x004f
#define SCE_NP_MATCHING2_ROOM_SEARCHABLE_INT_ATTR_EXTERNAL_5_ID     0x0050
#define SCE_NP_MATCHING2_ROOM_SEARCHABLE_INT_ATTR_EXTERNAL_6_ID     0x0051
#define SCE_NP_MATCHING2_ROOM_SEARCHABLE_INT_ATTR_EXTERNAL_7_ID     0x0052
#define SCE_NP_MATCHING2_ROOM_SEARCHABLE_INT_ATTR_EXTERNAL_8_ID     0x0053
#define SCE_NP_MATCHING2_LOBBYMEMBER_BIN_ATTR_INTERNAL_NUM          1
#define SCE_NP_MATCHING2_ROOMMEMBER_BIN_ATTR_INTERNAL_NUM           1
#define SCE_NP_MATCHING2_ROOM_SEARCHABLE_BIN_ATTR_EXTERNAL_NUM      1
#define SCE_NP_MATCHING2_LOBBY_BIN_ATTR_INTERNAL_NUM                2
#define SCE_NP_MATCHING2_ROOM_BIN_ATTR_EXTERNAL_NUM                 2
#define SCE_NP_MATCHING2_ROOM_BIN_ATTR_INTERNAL_NUM                 2
#define SCE_NP_MATCHING2_ROOM_SEARCHABLE_INT_ATTR_EXTERNAL_NUM      8

/* Errors from this library */
#define SCE_NP_MATCHING2_ERROR_INVALID_OPT_SIZE        0x80022315
#define SCE_NP_MATCHING2_ERROR_INVALID_PUSH_INDICATION 0x80022317

/* Errors from the server */
#define SCE_NP_MATCHING2_SERVER_ERROR_INVALID_SIGNATURE                               0x80022b0b
#define SCE_NP_MATCHING2_SERVER_ERROR_INVALID_SIGNED_INSTANCE_CONFIGURATION           0x80022b23
#define SCE_NP_MATCHING2_SERVER_ERROR_INVALID_SIGNED_INSTANCE_CONFIGURATION_SIGNATURE 0x80022b24
#define SCE_NP_MATCHING2_SERVER_ERROR_INVALID_SIGNED_INSTANCE_INFO                    0x80022b21
#define SCE_NP_MATCHING2_SERVER_ERROR_INVALID_SIGNED_INSTANCE_INFO_SIGNATURE          0x80022b22
#define SCE_NP_MATCHING2_SERVER_ERROR_INVALID_SIGNED_USER_INFO                        0x80022b1f
#define SCE_NP_MATCHING2_SERVER_ERROR_INVALID_SIGNED_USER_INFO_SIGNATURE              0x80022b20
#define SCE_NP_MATCHING2_SERVER_ERROR_INVALID_TICKET                                  0x80022b0a
#define SCE_NP_MATCHING2_SERVER_ERROR_END_OF_SERVICE                                  0x80022b04
#define SCE_NP_MATCHING2_SERVER_ERROR_PLAYER_BANNED                                   0x80022b06
#define SCE_NP_MATCHING2_SERVER_ERROR_BLOCKED                                         0x80022b08
#define SCE_NP_MATCHING2_SERVER_ERROR_UNSUPPORTED_NP_ENV                              0x80022b09
#define SCE_NP_MATCHING2_SERVER_ERROR_EXPIRED_TICKET                                  0x80022b0c
#define SCE_NP_MATCHING2_SERVER_ERROR_ENTITLEMENT_REQUIRED                            0x80022b0d
#define SCE_NP_MATCHING2_SERVER_ERROR_NO_SUCH_CONTEXT                                 0x80022b0e
#define SCE_NP_MATCHING2_SERVER_ERROR_CLOSED                                          0x80022b0f
#define SCE_NP_MATCHING2_SERVER_ERROR_NO_SUCH_TITLE                                   0x80022b10
#define SCE_NP_MATCHING2_SERVER_ERROR_NO_SUCH_LOBBY_INSTANCE                          0x80022b14
#define SCE_NP_MATCHING2_SERVER_ERROR_NO_SUCH_ROOM_INSTANCE                           0x80022b15
#define SCE_NP_MATCHING2_SERVER_ERROR_PASSWORD_MISMATCH                               0x80022b17
#define SCE_NP_MATCHING2_SERVER_ERROR_GROUP_FULL                                      0x80022b1b
#define SCE_NP_MATCHING2_SERVER_ERROR_NO_SUCH_USER                                    0x80022b1c
#define SCE_NP_MATCHING2_SERVER_ERROR_TITLE_PASSPHRASE_MISMATCH                       0x80022b1e
#define SCE_NP_MATCHING2_SERVER_ERROR_DUPLICATE_LOBBY                                 0x80022b25
#define SCE_NP_MATCHING2_SERVER_ERROR_DUPLICATE_ROOM                                  0x80022b26
#define SCE_NP_MATCHING2_SERVER_ERROR_BANNED_CONSOLE                                  0x80022b28
#define SCE_NP_MATCHING2_SERVER_ERROR_NO_JOIN_GROUP_LABEL                             0x80022b29
#define SCE_NP_MATCHING2_SERVER_ERROR_NO_SUCH_GROUP                                   0x80022b2a
#define SCE_NP_MATCHING2_SERVER_ERROR_NO_PASSWORD                                     0x80022b2b
#define SCE_NP_MATCHING2_SERVER_ERROR_MAX_OVER_SLOT_GROUP                             0x80022b2c
#define SCE_NP_MATCHING2_SERVER_ERROR_MAX_OVER_PASSWORD_MASK                          0x80022b2d
#define SCE_NP_MATCHING2_SERVER_ERROR_DUPLICATE_GROUP_LABEL                           0x80022b2e
#define SCE_NP_MATCHING2_SERVER_ERROR_REQUEST_OVERFLOW                                0x80022b2f
#define SCE_NP_MATCHING2_SERVER_ERROR_NAT_TYPE_MISMATCH                               0x80022b31
#define SCE_NP_MATCHING2_SERVER_ERROR_ROOM_INCONSISTENCY                              0x80022b32
#define SCE_NP_MATCHING2_SERVER_ERROR_BLOCKED_USER_IN_ROOM                            0x80022b33

/* Errors from the resolver */
#define SCE_NP_MATCHING2_RESOLVER_ERROR_RES_NOT_IMPLEMENTED 0x800223b5
#define SCE_NP_MATCHING2_RESOLVER_ERROR_RES_SERVER_REFUSED  0x800223b6

/* Limits and other values */
#define SCE_NP_MATCHING2_ATTR_BIN_MAX_SIZE                                 256
#define SCE_NP_MATCHING2_CASTTYPE_MULTICAST_TEAM                           4
#define SCE_NP_MATCHING2_GET_ROOM_DATA_EXTERNAL_LIST_ROOM_NUM_MAX          20
#define SCE_NP_MATCHING2_GET_USER_INFO_LIST_NPID_NUM_MAX                   25
#define SCE_NP_MATCHING2_INVITATION_OPTION_DATA_MAX_SIZE                   32
#define SCE_NP_MATCHING2_INVITATION_TARGET_SESSION_MAX                     2
#define SCE_NP_MATCHING2_LOBBY_MEMBER_DATA_INTERNAL_EXTENDED_DATA_LIST_MAX 64
#define SCE_NP_MATCHING2_LOBBY_MEMBER_DATA_INTERNAL_LIST_MAX               256
#define SCE_NP_MATCHING2_PRESENCE_OPTION_DATA_MAX_SIZE                     16
#define SCE_NP_MATCHING2_RANGE_FILTER_MAX                                  20
#define SCE_NP_MATCHING2_RANGE_FILTER_START_INDEX_MIN                      1
#define SCE_NP_MATCHING2_ROOM_ALLOWED_USER_MAX                             100
#define SCE_NP_MATCHING2_ROOM_BLOCKED_USER_MAX                             100
#define SCE_NP_MATCHING2_ROOM_GROUP_ID_MAX                                 15
#define SCE_NP_MATCHING2_SERVER_STATUS_AVAILABLE                           1
#define SCE_NP_MATCHING2_SERVER_STATUS_BUSY                                3
#define SCE_NP_MATCHING2_SERVER_STATUS_MAINTENANCE                         4
#define SCE_NP_MATCHING2_SERVER_STATUS_UNAVAILABLE                         2
#define SCE_NP_MATCHING2_SESSION_NAME_MAX_SIZE                             64
#define SCE_NP_MATCHING2_SIGNALING_EVENT_Dead                              0x5101
#define SCE_NP_MATCHING2_SIGNALING_EVENT_Established                       0x5102
#define SCE_NP_MATCHING2_SIGNALING_EVENT_NetInfoResult                     0x5103
#define SCE_NP_MATCHING2_SIGNALING_NETINFO_NAT_STATUS_TYPE                 1
#define SCE_NP_MATCHING2_SIGNALING_NETINFO_NAT_STATUS_TYPE2                2
#define SCE_NP_MATCHING2_SIGNALING_NETINFO_NAT_STATUS_TYPE3                3
#define SCE_NP_MATCHING2_SIGNALING_NETINFO_NAT_STATUS_UNKNOWN              0
#define SCE_NP_MATCHING2_USER_BIN_ATTR_1_ID                                0x005f
#define SCE_NP_MATCHING2_USER_BIN_ATTR_MAX_SIZE                            128
#define SCE_NP_MATCHING2_USER_BIN_ATTR_NUM                                 1

typedef uint16_t SceNpMatching2ServerId;
typedef uint32_t SceNpMatching2WorldId;
typedef uint16_t SceNpMatching2WorldNumber;
typedef uint64_t SceNpMatching2LobbyId;
typedef uint16_t SceNpMatching2LobbyNumber;
typedef uint16_t SceNpMatching2LobbyMemberId;
typedef uint64_t SceNpMatching2RoomId;
typedef uint16_t SceNpMatching2RoomNumber;
typedef uint16_t SceNpMatching2RoomMemberId;
typedef uint8_t SceNpMatching2RoomGroupId;
typedef uint8_t SceNpMatching2TeamId;
typedef uint16_t SceNpMatching2ContextId;
typedef uint32_t SceNpMatching2RequestId;
typedef uint16_t SceNpMatching2AttributeId;
typedef uint32_t SceNpMatching2FlagAttr;
typedef uint8_t SceNpMatching2NatType;
typedef uint8_t SceNpMatching2Operator;
typedef uint8_t SceNpMatching2CastType;
typedef uint8_t SceNpMatching2SessionType;
typedef uint8_t SceNpMatching2SignalingType;
typedef uint8_t SceNpMatching2SignalingFlag;
typedef uint8_t SceNpMatching2EventCause;
typedef uint8_t SceNpMatching2ServerStatus;
typedef uint8_t SceNpMatching2Role;
typedef uint8_t SceNpMatching2BlockKickFlag;
typedef uint64_t SceNpMatching2RoomPasswordSlotMask;
typedef uint64_t SceNpMatching2RoomJoinedSlotMask;
typedef uint16_t SceNpMatching2Event;
typedef uint32_t SceNpMatching2EventKey;
typedef uint32_t SceNpMatching2SignalingRequestId;
typedef SceNpCommunicationPassphrase SceNpMatching2TitlePassphrase;

typedef void (*SceNpMatching2RequestCallback)(SceNpMatching2ContextId ctxId, SceNpMatching2RequestId reqId, SceNpMatching2Event event, SceNpMatching2EventKey eventKey, int32_t errorCode, uint32_t dataSize, void *arg);
typedef void (*SceNpMatching2RoomEventCallback)(SceNpMatching2ContextId ctxId, SceNpMatching2RoomId roomId, SceNpMatching2Event event, SceNpMatching2EventKey eventKey, int32_t errorCode, uint32_t dataSize, void *arg);
typedef void (*SceNpMatching2RoomMessageCallback)(SceNpMatching2ContextId ctxId, SceNpMatching2RoomId roomId, SceNpMatching2RoomMemberId srcMemberId, SceNpMatching2Event event, SceNpMatching2EventKey eventKey, int32_t errorCode, uint32_t dataSize, void *arg);
typedef void (*SceNpMatching2LobbyEventCallback)(SceNpMatching2ContextId ctxId, SceNpMatching2LobbyId lobbyId, SceNpMatching2Event event, SceNpMatching2EventKey eventKey, int32_t errorCode, uint32_t dataSize, void *arg);
typedef void (*SceNpMatching2LobbyMessageCallback)(SceNpMatching2ContextId ctxId, SceNpMatching2LobbyId lobbyId, SceNpMatching2LobbyMemberId srcMemberId, SceNpMatching2Event event, SceNpMatching2EventKey eventKey, int32_t errorCode, uint32_t dataSize, void *arg);
typedef void (*SceNpMatching2SignalingCallback)(SceNpMatching2ContextId ctxId, SceNpMatching2RoomId roomId, SceNpMatching2RoomMemberId peerMemberId, SceNpMatching2Event event, int32_t errorCode, void *arg);
typedef void (*SceNpMatching2ContextCallback)(SceNpMatching2ContextId ctxId, SceNpMatching2Event event, SceNpMatching2EventCause eventCause, int32_t errorCode, void *arg);

typedef struct SceNpMatching2SessionPassword { uint8_t data[SCE_NP_MATCHING2_SESSION_PASSWORD_SIZE]; } SceNpMatching2SessionPassword;
typedef struct SceNpMatching2GroupLabel { uint8_t data[SCE_NP_MATCHING2_GROUP_LABEL_SIZE]; } SceNpMatching2GroupLabel;

typedef struct SceNpMatching2PresenceOptionData {
    uint8_t data[SCE_NP_MATCHING2_PRESENCE_OPTION_DATA_SIZE];
    uint32_t len;
} SceNpMatching2PresenceOptionData;

typedef struct SceNpMatching2IntAttr {
    SceNpMatching2AttributeId id;
    uint8_t padding[2];
    uint32_t num;
} SceNpMatching2IntAttr;

typedef struct SceNpMatching2BinAttr {
    SceNpMatching2AttributeId id;
    uint8_t padding[2];
    uint8_t *ptr ATTRIBUTE_PRXPTR;
    uint32_t size;
} SceNpMatching2BinAttr;

typedef struct SceNpMatching2RangeFilter { uint32_t startIndex; uint32_t max; } SceNpMatching2RangeFilter;
typedef struct SceNpMatching2Range { uint32_t startIndex; uint32_t total; uint32_t size; } SceNpMatching2Range;

typedef struct SceNpMatching2RequestOptParam {
    SceNpMatching2RequestCallback cbFunc ATTRIBUTE_PRXPTR;
    void *cbFuncArg ATTRIBUTE_PRXPTR;
    uint32_t timeout;
    uint16_t appReqId;
    uint8_t padding[2];
} SceNpMatching2RequestOptParam;

typedef struct SceNpMatching2UtilityInitParam {
    uint32_t containerId;
    uint32_t requestCbQueueLen;
    uint32_t sessionEventCbQueueLen;
    uint32_t sessionMsgCbQueueLen;
    uint8_t reserved[16];
} SceNpMatching2UtilityInitParam;

typedef struct SceNpMatching2MemoryInfo {
    uint32_t totalMemSize;
    uint32_t curMemUsage;
    uint32_t maxMemUsage;
    uint8_t reserved[12];
} SceNpMatching2MemoryInfo;

typedef struct SceNpMatching2CbQueueInfo {
    uint32_t requestCbQueueLen;
    uint32_t curRequestCbQueueLen;
    uint32_t maxRequestCbQueueLen;
    uint32_t sessionEventCbQueueLen;
    uint32_t curSessionEventCbQueueLen;
    uint32_t maxSessionEventCbQueueLen;
    uint32_t sessionMsgCbQueueLen;
    uint32_t curSessionMsgCbQueueLen;
    uint32_t maxSessionMsgCbQueueLen;
    uint8_t reserved[12];
} SceNpMatching2CbQueueInfo;

typedef struct SceNpMatching2SignalingNetInfo {
    uint32_t size;
    struct in_addr localAddr;
    struct in_addr mappedAddr;
    uint32_t natStatus;
} SceNpMatching2SignalingNetInfo;

typedef struct SceNpMatching2JoinedSessionInfo {
    uint8_t sessionType;
    uint8_t padding1[1];
    SceNpMatching2ServerId serverId;
    SceNpMatching2WorldId worldId;
    SceNpMatching2LobbyId lobbyId;
    SceNpMatching2RoomId roomId;
    CellRtcTick joinDate;
} SceNpMatching2JoinedSessionInfo;

typedef struct SceNpMatching2UserInfo {
    struct SceNpMatching2UserInfo *next ATTRIBUTE_PRXPTR;
    SceNpUserInfo2 userInfo;
    SceNpMatching2BinAttr *userBinAttr ATTRIBUTE_PRXPTR;
    uint32_t userBinAttrNum;
    SceNpMatching2JoinedSessionInfo *joinedSessionInfo ATTRIBUTE_PRXPTR;
    uint32_t joinedSessionInfoNum;
} SceNpMatching2UserInfo;

typedef struct SceNpMatching2Server {
    SceNpMatching2ServerId serverId;
    SceNpMatching2ServerStatus status;
    uint8_t padding[1];
} SceNpMatching2Server;

typedef struct SceNpMatching2World {
    SceNpMatching2WorldId worldId;
    uint32_t numOfLobby;
    uint32_t maxNumOfTotalLobbyMember;
    uint32_t curNumOfTotalLobbyMember;
    uint32_t curNumOfRoom;
    uint32_t curNumOfTotalRoomMember;
    uint8_t withEntitlementId;
    SceNpEntitlementId entitlementId;
    uint8_t padding[3];
} SceNpMatching2World;

typedef struct SceNpMatching2RoomGroup {
    SceNpMatching2RoomGroupId groupId;
    uint8_t withPassword;
    uint8_t withLabel;
    uint8_t padding[1];
    SceNpMatching2GroupLabel label;
    uint32_t slotNum;
    uint32_t curGroupMemberNum;
} SceNpMatching2RoomGroup;

typedef union SceNpMatching2RoomMessageDestination {
    SceNpMatching2RoomMemberId unicastTarget;
    struct {
        SceNpMatching2RoomMemberId *memberId ATTRIBUTE_PRXPTR;
        uint32_t memberIdNum;
    } multicastTarget;
    SceNpMatching2TeamId multicastTargetTeamId;
} SceNpMatching2RoomMessageDestination;

typedef union SceNpMatching2LobbyMessageDestination {
    SceNpMatching2LobbyMemberId unicastTarget;
    struct {
        SceNpMatching2LobbyMemberId *memberId ATTRIBUTE_PRXPTR;
        uint32_t memberIdNum;
    } multicastTarget;
} SceNpMatching2LobbyMessageDestination;

typedef struct SceNpMatching2InvitationData {
    SceNpMatching2JoinedSessionInfo *targetSession ATTRIBUTE_PRXPTR;
    uint32_t targetSessionNum;
    void *optData ATTRIBUTE_PRXPTR;
    uint32_t optDataLen;
} SceNpMatching2InvitationData;

typedef struct SceNpMatching2SignalingOptParam {
    SceNpMatching2SignalingType type;
    SceNpMatching2SignalingFlag flag;
    SceNpMatching2RoomMemberId hubMemberId;
    uint8_t reserved2[4];
} SceNpMatching2SignalingOptParam;

typedef struct SceNpMatching2RoomSlotInfo {
    SceNpMatching2RoomId roomId;
    SceNpMatching2RoomJoinedSlotMask joinedSlotMask;
    SceNpMatching2RoomPasswordSlotMask passwordSlotMask;
    uint16_t publicSlotNum;
    uint16_t privateSlotNum;
    uint16_t openPublicSlotNum;
    uint16_t openPrivateSlotNum;
} SceNpMatching2RoomSlotInfo;

/* Search filters (SceNpMatching2SearchRoomRequest). */
typedef struct SceNpMatching2IntSearchFilter {
    SceNpMatching2Operator searchOperator;
    uint8_t padding[3];
    SceNpMatching2IntAttr attr;
} SceNpMatching2IntSearchFilter;

typedef struct SceNpMatching2BinSearchFilter {
    SceNpMatching2Operator searchOperator;
    uint8_t padding[3];
    SceNpMatching2BinAttr attr;
} SceNpMatching2BinSearchFilter;

/* Room group settings (create/join, set room data). */
typedef struct SceNpMatching2RoomGroupConfig {
    uint32_t slotNum;
    bool withLabel;
    SceNpMatching2GroupLabel label;
    bool withPassword;
    uint8_t padding[2];
} SceNpMatching2RoomGroupConfig;

typedef struct SceNpMatching2RoomGroupPasswordConfig {
    SceNpMatching2RoomGroupId groupId;
    bool withPassword;
    uint8_t padding[1];
} SceNpMatching2RoomGroupPasswordConfig;

/* Internal binary attributes as the server reports them: the attribute plus
 * when, and for room/lobby data by whom, it was last updated.  Arrays of
 * these are 24-byte records, not SceNpMatching2BinAttr. */
typedef struct SceNpMatching2RoomBinAttrInternal {
    CellRtcTick updateDate;
    SceNpMatching2RoomMemberId updateMemberId;
    uint8_t padding[2];
    SceNpMatching2BinAttr data;
} SceNpMatching2RoomBinAttrInternal;

typedef struct SceNpMatching2RoomMemberBinAttrInternal {
    CellRtcTick updateDate;
    SceNpMatching2BinAttr data;
    uint8_t padding[4];
} SceNpMatching2RoomMemberBinAttrInternal;

typedef struct SceNpMatching2LobbyBinAttrInternal {
    CellRtcTick updateDate;
    SceNpMatching2LobbyMemberId updateMemberId;
    uint8_t padding[2];
    SceNpMatching2BinAttr data;
} SceNpMatching2LobbyBinAttrInternal;

typedef struct SceNpMatching2LobbyMemberBinAttrInternal {
    CellRtcTick updateDate;
    SceNpMatching2BinAttr data;
    uint8_t padding[4];
} SceNpMatching2LobbyMemberBinAttrInternal;

typedef struct SceNpMatching2LobbyMemberIdList {
    SceNpMatching2LobbyMemberId *memberId ATTRIBUTE_PRXPTR;
    uint32_t memberIdNum;
    SceNpMatching2LobbyMemberId me;
    uint8_t padding[6];
} SceNpMatching2LobbyMemberIdList;

typedef struct SceNpMatching2RoomMemberDataInternal {
    struct SceNpMatching2RoomMemberDataInternal *next ATTRIBUTE_PRXPTR;
    SceNpUserInfo2 userInfo;
    CellRtcTick joinDate;
    SceNpMatching2RoomMemberId memberId;
    SceNpMatching2TeamId teamId;
    uint8_t padding1[1];
    SceNpMatching2RoomGroup *roomGroup ATTRIBUTE_PRXPTR;
    SceNpMatching2NatType natType;
    uint8_t padding2[3];
    SceNpMatching2FlagAttr flagAttr;
    SceNpMatching2RoomMemberBinAttrInternal *roomMemberBinAttrInternal ATTRIBUTE_PRXPTR;
    uint32_t roomMemberBinAttrInternalNum;
} SceNpMatching2RoomMemberDataInternal;

typedef struct SceNpMatching2RoomMemberDataInternalList {
    SceNpMatching2RoomMemberDataInternal *members ATTRIBUTE_PRXPTR;
    uint32_t membersNum;
    SceNpMatching2RoomMemberDataInternal *me ATTRIBUTE_PRXPTR;
    SceNpMatching2RoomMemberDataInternal *owner ATTRIBUTE_PRXPTR;
} SceNpMatching2RoomMemberDataInternalList;

typedef struct SceNpMatching2RoomDataInternal {
    SceNpMatching2ServerId serverId;
    uint8_t padding1[2];
    SceNpMatching2WorldId worldId;
    SceNpMatching2LobbyId lobbyId;
    SceNpMatching2RoomId roomId;
    SceNpMatching2RoomPasswordSlotMask passwordSlotMask;
    uint32_t maxSlot;
    /* memberList, also reachable as the four fields it holds. */
    __extension__ union {
        SceNpMatching2RoomMemberDataInternalList memberList;
        __extension__ struct {
            SceNpMatching2RoomMemberDataInternal *members ATTRIBUTE_PRXPTR;
            uint32_t membersNum;
            SceNpMatching2RoomMemberDataInternal *me ATTRIBUTE_PRXPTR;
            SceNpMatching2RoomMemberDataInternal *owner ATTRIBUTE_PRXPTR;
        };
    };
    SceNpMatching2RoomGroup *roomGroup ATTRIBUTE_PRXPTR;
    uint32_t roomGroupNum;
    SceNpMatching2FlagAttr flagAttr;
    SceNpMatching2RoomBinAttrInternal *roomBinAttrInternal ATTRIBUTE_PRXPTR;
    uint32_t roomBinAttrInternalNum;
} SceNpMatching2RoomDataInternal;

/* External member and lobby records (search and list results). */
typedef struct SceNpMatching2RoomMemberDataExternal {
    struct SceNpMatching2RoomMemberDataExternal *next ATTRIBUTE_PRXPTR;
    SceNpUserInfo2 userInfo;
    CellRtcTick joinDate;
    SceNpMatching2Role role;
    uint8_t padding[7];
} SceNpMatching2RoomMemberDataExternal;

typedef struct SceNpMatching2LobbyDataExternal {
    struct SceNpMatching2LobbyDataExternal *next ATTRIBUTE_PRXPTR;
    SceNpMatching2ServerId serverId;
    uint8_t padding1[2];
    SceNpMatching2WorldId worldId;
    uint8_t padding2[4];
    SceNpMatching2LobbyId lobbyId;
    uint32_t maxSlot;
    uint32_t curMemberNum;
    SceNpMatching2FlagAttr flagAttr;
    SceNpMatching2IntAttr *lobbySearchableIntAttrExternal ATTRIBUTE_PRXPTR;
    uint32_t lobbySearchableIntAttrExternalNum;
    SceNpMatching2BinAttr *lobbySearchableBinAttrExternal ATTRIBUTE_PRXPTR;
    uint32_t lobbySearchableBinAttrExternalNum;
    SceNpMatching2BinAttr *lobbyBinAttrExternal ATTRIBUTE_PRXPTR;
    uint32_t lobbyBinAttrExternalNum;
    uint8_t padding3[4];
} SceNpMatching2LobbyDataExternal;

/* Internal lobby records (join/get lobby data). */
typedef struct SceNpMatching2LobbyDataInternal {
    SceNpMatching2ServerId serverId;
    uint8_t padding1[2];
    SceNpMatching2WorldId worldId;
    SceNpMatching2LobbyId lobbyId;
    uint32_t maxSlot;
    SceNpMatching2LobbyMemberIdList memberIdList;
    SceNpMatching2FlagAttr flagAttr;
    SceNpMatching2LobbyBinAttrInternal *lobbyBinAttrInternal ATTRIBUTE_PRXPTR;
    uint32_t lobbyBinAttrInternalNum;
} SceNpMatching2LobbyDataInternal;

typedef struct SceNpMatching2LobbyMemberDataInternal {
    struct SceNpMatching2LobbyMemberDataInternal *next ATTRIBUTE_PRXPTR;
    SceNpUserInfo2 userInfo;
    CellRtcTick joinDate;
    SceNpMatching2LobbyMemberId memberId;
    uint8_t padding[2];
    SceNpMatching2FlagAttr flagAttr;
    SceNpMatching2JoinedSessionInfo *joinedSessionInfo ATTRIBUTE_PRXPTR;
    uint32_t joinedSessionInfoNum;
    SceNpMatching2LobbyMemberBinAttrInternal *lobbyMemberBinAttrInternal ATTRIBUTE_PRXPTR;
    uint32_t lobbyMemberBinAttrInternalNum;
} SceNpMatching2LobbyMemberDataInternal;

/* Event data: what sceNpMatching2GetEventData() copies out for a room,
 * room member, lobby or signaling event. */
typedef struct SceNpMatching2RoomUpdateInfo {
    SceNpMatching2EventCause eventCause;
    uint8_t padding[3];
    int32_t errorCode;
    SceNpMatching2PresenceOptionData optData;
} SceNpMatching2RoomUpdateInfo;

typedef struct SceNpMatching2RoomMemberUpdateInfo {
    SceNpMatching2RoomMemberDataInternal *roomMemberDataInternal ATTRIBUTE_PRXPTR;
    SceNpMatching2EventCause eventCause;
    uint8_t padding[3];
    SceNpMatching2PresenceOptionData optData;
} SceNpMatching2RoomMemberUpdateInfo;

typedef struct SceNpMatching2RoomOwnerUpdateInfo {
    SceNpMatching2RoomMemberId prevOwner;
    SceNpMatching2RoomMemberId newOwner;
    SceNpMatching2EventCause eventCause;
    uint8_t padding[3];
    SceNpMatching2SessionPassword *roomPassword ATTRIBUTE_PRXPTR;
    SceNpMatching2PresenceOptionData optData;
} SceNpMatching2RoomOwnerUpdateInfo;

/* Elements of the update-info pointer arrays below: the library writes
 * arrays of 32-bit PRX pointers, so the element type is narrowed too, not
 * only the pointer to the array (an LP64 build would otherwise index
 * 8-byte elements). */
typedef SceNpMatching2RoomGroup *__ps3dk_np2_room_group_ptr ATTRIBUTE_PRXPTR;
typedef SceNpMatching2RoomBinAttrInternal *__ps3dk_np2_room_bin_attr_ptr ATTRIBUTE_PRXPTR;
typedef SceNpMatching2RoomMemberBinAttrInternal *__ps3dk_np2_room_member_bin_attr_ptr ATTRIBUTE_PRXPTR;

typedef struct SceNpMatching2RoomDataInternalUpdateInfo {
    SceNpMatching2RoomDataInternal *newRoomDataInternal ATTRIBUTE_PRXPTR;
    SceNpMatching2FlagAttr *newFlagAttr ATTRIBUTE_PRXPTR;
    SceNpMatching2FlagAttr *prevFlagAttr ATTRIBUTE_PRXPTR;
    SceNpMatching2RoomPasswordSlotMask *newRoomPasswordSlotMask ATTRIBUTE_PRXPTR;
    SceNpMatching2RoomPasswordSlotMask *prevRoomPasswordSlotMask ATTRIBUTE_PRXPTR;
    __ps3dk_np2_room_group_ptr *newRoomGroup ATTRIBUTE_PRXPTR;
    uint32_t newRoomGroupNum;
    __ps3dk_np2_room_bin_attr_ptr *newRoomBinAttrInternal ATTRIBUTE_PRXPTR;
    uint32_t newRoomBinAttrInternalNum;
} SceNpMatching2RoomDataInternalUpdateInfo;

typedef struct SceNpMatching2RoomMemberDataInternalUpdateInfo {
    SceNpMatching2RoomMemberDataInternal *newRoomMemberDataInternal ATTRIBUTE_PRXPTR;
    SceNpMatching2FlagAttr *newFlagAttr ATTRIBUTE_PRXPTR;
    SceNpMatching2FlagAttr *prevFlagAttr ATTRIBUTE_PRXPTR;
    SceNpMatching2TeamId *newTeamId ATTRIBUTE_PRXPTR;
    __ps3dk_np2_room_member_bin_attr_ptr *newRoomMemberBinAttrInternal ATTRIBUTE_PRXPTR;
    uint32_t newRoomMemberBinAttrInternalNum;
} SceNpMatching2RoomMemberDataInternalUpdateInfo;

typedef struct SceNpMatching2RoomMessageInfo {
    bool filtered;
    SceNpMatching2CastType castType;
    uint8_t padding[2];
    SceNpMatching2RoomMessageDestination *dst ATTRIBUTE_PRXPTR;
    SceNpUserInfo2 *srcMember ATTRIBUTE_PRXPTR;
    const void *msg ATTRIBUTE_PRXPTR;
    uint32_t msgLen;
} SceNpMatching2RoomMessageInfo;

typedef struct SceNpMatching2LobbyUpdateInfo {
    SceNpMatching2EventCause eventCause;
    uint8_t padding[3];
    int32_t errorCode;
} SceNpMatching2LobbyUpdateInfo;

typedef struct SceNpMatching2LobbyMemberUpdateInfo {
    SceNpMatching2LobbyMemberDataInternal *lobbyMemberDataInternal ATTRIBUTE_PRXPTR;
    SceNpMatching2EventCause eventCause;
    uint8_t padding[3];
    SceNpMatching2PresenceOptionData optData;
} SceNpMatching2LobbyMemberUpdateInfo;

typedef struct SceNpMatching2LobbyMemberDataInternalUpdateInfo {
    SceNpMatching2LobbyMemberId memberId;
    uint8_t padding[2];
    SceNpId npId;
    SceNpMatching2FlagAttr flagFilter;
    SceNpMatching2FlagAttr newFlagAttr;
    SceNpMatching2JoinedSessionInfo *newJoinedSessionInfo ATTRIBUTE_PRXPTR;
    uint32_t newJoinedSessionInfoNum;
    SceNpMatching2LobbyMemberBinAttrInternal *newLobbyMemberBinAttrInternal ATTRIBUTE_PRXPTR;
    uint32_t newLobbyMemberBinAttrInternalNum;
} SceNpMatching2LobbyMemberDataInternalUpdateInfo;

typedef struct SceNpMatching2LobbyMessageInfo {
    bool filtered;
    SceNpMatching2CastType castType;
    uint8_t padding[2];
    SceNpMatching2LobbyMessageDestination *dst ATTRIBUTE_PRXPTR;
    SceNpUserInfo2 *srcMember ATTRIBUTE_PRXPTR;
    const void *msg ATTRIBUTE_PRXPTR;
    uint32_t msgLen;
} SceNpMatching2LobbyMessageInfo;

typedef struct SceNpMatching2LobbyInvitationInfo {
    SceNpMatching2CastType castType;
    uint8_t padding[3];
    SceNpMatching2LobbyMessageDestination *dst ATTRIBUTE_PRXPTR;
    SceNpUserInfo2 *srcMember ATTRIBUTE_PRXPTR;
    SceNpMatching2InvitationData invitationData;
} SceNpMatching2LobbyInvitationInfo;

typedef struct SceNpMatching2SignalingOptParamUpdateInfo {
    SceNpMatching2SignalingOptParam newSignalingOptParam;
} SceNpMatching2SignalingOptParamUpdateInfo;

typedef struct SceNpMatching2RoomDataExternal {
    struct SceNpMatching2RoomDataExternal *next ATTRIBUTE_PRXPTR;
    SceNpMatching2ServerId serverId;
    uint8_t padding1[2];
    SceNpMatching2WorldId worldId;
    uint16_t publicSlotNum;
    uint16_t privateSlotNum;
    SceNpMatching2LobbyId lobbyId;
    SceNpMatching2RoomId roomId;
    uint16_t openPublicSlotNum;
    uint16_t maxSlot;
    uint16_t openPrivateSlotNum;
    uint16_t curMemberNum;
    SceNpMatching2RoomPasswordSlotMask passwordSlotMask;
    SceNpUserInfo2 *owner ATTRIBUTE_PRXPTR;
    SceNpMatching2RoomGroup *roomGroup ATTRIBUTE_PRXPTR;
    uint32_t roomGroupNum;
    SceNpMatching2FlagAttr flagAttr;
    SceNpMatching2IntAttr *roomSearchableIntAttrExternal ATTRIBUTE_PRXPTR;
    uint32_t roomSearchableIntAttrExternalNum;
    SceNpMatching2BinAttr *roomSearchableBinAttrExternal ATTRIBUTE_PRXPTR;
    uint32_t roomSearchableBinAttrExternalNum;
    SceNpMatching2BinAttr *roomBinAttrExternal ATTRIBUTE_PRXPTR;
    uint32_t roomBinAttrExternalNum;
} SceNpMatching2RoomDataExternal;

typedef struct SceNpMatching2CreateServerContextRequest { SceNpMatching2ServerId serverId; } SceNpMatching2CreateServerContextRequest;
typedef struct SceNpMatching2DeleteServerContextRequest { SceNpMatching2ServerId serverId; } SceNpMatching2DeleteServerContextRequest;
typedef struct SceNpMatching2GetServerInfoRequest { SceNpMatching2ServerId serverId; } SceNpMatching2GetServerInfoRequest;
typedef struct SceNpMatching2GetServerInfoResponse { SceNpMatching2Server server; } SceNpMatching2GetServerInfoResponse;
typedef struct SceNpMatching2GetWorldInfoListRequest { SceNpMatching2ServerId serverId; } SceNpMatching2GetWorldInfoListRequest;
typedef struct SceNpMatching2GetWorldInfoListResponse { SceNpMatching2World *world ATTRIBUTE_PRXPTR; uint32_t worldNum; } SceNpMatching2GetWorldInfoListResponse;

typedef struct SceNpMatching2SetUserInfoRequest {
    SceNpMatching2ServerId serverId;
    uint8_t padding[2];
    SceNpMatching2BinAttr *userBinAttr ATTRIBUTE_PRXPTR;
    uint32_t userBinAttrNum;
} SceNpMatching2SetUserInfoRequest;

typedef struct SceNpMatching2GetUserInfoListRequest {
    SceNpMatching2ServerId serverId;
    uint8_t padding[2];
    SceNpId *npId ATTRIBUTE_PRXPTR;
    uint32_t npIdNum;
    SceNpMatching2AttributeId *attrId ATTRIBUTE_PRXPTR;
    uint32_t attrIdNum;
    int32_t option;
} SceNpMatching2GetUserInfoListRequest;

typedef struct SceNpMatching2GetUserInfoListResponse { SceNpMatching2UserInfo *userInfo ATTRIBUTE_PRXPTR; uint32_t userInfoNum; } SceNpMatching2GetUserInfoListResponse;
typedef struct SceNpMatching2GetRoomMemberDataExternalListRequest { SceNpMatching2RoomId roomId; } SceNpMatching2GetRoomMemberDataExternalListRequest;
typedef struct SceNpMatching2GetRoomMemberDataExternalListResponse { SceNpMatching2RoomMemberDataExternal *roomMemberDataExternal ATTRIBUTE_PRXPTR; uint32_t roomMemberDataExternalNum; } SceNpMatching2GetRoomMemberDataExternalListResponse;

typedef struct SceNpMatching2SetRoomDataExternalRequest {
    SceNpMatching2RoomId roomId;
    SceNpMatching2IntAttr *roomSearchableIntAttrExternal ATTRIBUTE_PRXPTR;
    uint32_t roomSearchableIntAttrExternalNum;
    SceNpMatching2BinAttr *roomSearchableBinAttrExternal ATTRIBUTE_PRXPTR;
    uint32_t roomSearchableBinAttrExternalNum;
    SceNpMatching2BinAttr *roomBinAttrExternal ATTRIBUTE_PRXPTR;
    uint32_t roomBinAttrExternalNum;
} SceNpMatching2SetRoomDataExternalRequest;

typedef struct SceNpMatching2GetRoomDataExternalListRequest {
    SceNpMatching2RoomId *roomId ATTRIBUTE_PRXPTR;
    uint32_t roomIdNum;
    const SceNpMatching2AttributeId *attrId ATTRIBUTE_PRXPTR;
    uint32_t attrIdNum;
} SceNpMatching2GetRoomDataExternalListRequest;

typedef struct SceNpMatching2GetRoomDataExternalListResponse { SceNpMatching2RoomDataExternal *roomDataExternal ATTRIBUTE_PRXPTR; uint32_t roomDataExternalNum; } SceNpMatching2GetRoomDataExternalListResponse;

typedef struct SceNpMatching2CreateJoinRoomRequest {
    SceNpMatching2WorldId worldId;
    uint8_t padding1[4];
    SceNpMatching2LobbyId lobbyId;
    uint32_t maxSlot;
    SceNpMatching2FlagAttr flagAttr;
    SceNpMatching2BinAttr *roomBinAttrInternal ATTRIBUTE_PRXPTR;
    uint32_t roomBinAttrInternalNum;
    SceNpMatching2IntAttr *roomSearchableIntAttrExternal ATTRIBUTE_PRXPTR;
    uint32_t roomSearchableIntAttrExternalNum;
    SceNpMatching2BinAttr *roomSearchableBinAttrExternal ATTRIBUTE_PRXPTR;
    uint32_t roomSearchableBinAttrExternalNum;
    SceNpMatching2BinAttr *roomBinAttrExternal ATTRIBUTE_PRXPTR;
    uint32_t roomBinAttrExternalNum;
    SceNpMatching2SessionPassword *roomPassword ATTRIBUTE_PRXPTR;
    SceNpMatching2RoomGroupConfig *groupConfig ATTRIBUTE_PRXPTR;
    uint32_t groupConfigNum;
    SceNpMatching2RoomPasswordSlotMask *passwordSlotMask ATTRIBUTE_PRXPTR;
    SceNpId *allowedUser ATTRIBUTE_PRXPTR;
    uint32_t allowedUserNum;
    SceNpId *blockedUser ATTRIBUTE_PRXPTR;
    uint32_t blockedUserNum;
    SceNpMatching2GroupLabel *joinRoomGroupLabel ATTRIBUTE_PRXPTR;
    SceNpMatching2BinAttr *roomMemberBinAttrInternal ATTRIBUTE_PRXPTR;
    uint32_t roomMemberBinAttrInternalNum;
    SceNpMatching2TeamId teamId;
    uint8_t padding2[3];
    SceNpMatching2SignalingOptParam *sigOptParam ATTRIBUTE_PRXPTR;
    uint8_t padding3[4];
} SceNpMatching2CreateJoinRoomRequest;

typedef struct SceNpMatching2CreateJoinRoomResponse { SceNpMatching2RoomDataInternal *roomDataInternal ATTRIBUTE_PRXPTR; } SceNpMatching2CreateJoinRoomResponse;

typedef struct SceNpMatching2JoinRoomRequest {
    SceNpMatching2RoomId roomId;
    SceNpMatching2SessionPassword *roomPassword ATTRIBUTE_PRXPTR;
    SceNpMatching2GroupLabel *joinRoomGroupLabel ATTRIBUTE_PRXPTR;
    SceNpMatching2BinAttr *roomMemberBinAttrInternal ATTRIBUTE_PRXPTR;
    uint32_t roomMemberBinAttrInternalNum;
    SceNpMatching2PresenceOptionData optData;
    SceNpMatching2TeamId teamId;
    uint8_t padding[3];
} SceNpMatching2JoinRoomRequest;

typedef struct SceNpMatching2JoinRoomResponse { SceNpMatching2RoomDataInternal *roomDataInternal ATTRIBUTE_PRXPTR; } SceNpMatching2JoinRoomResponse;
typedef struct SceNpMatching2LeaveRoomRequest { SceNpMatching2RoomId roomId; SceNpMatching2PresenceOptionData optData; uint8_t padding[4]; } SceNpMatching2LeaveRoomRequest;
typedef struct SceNpMatching2GrantRoomOwnerRequest { SceNpMatching2RoomId roomId; SceNpMatching2RoomMemberId newOwner; uint8_t padding[2]; SceNpMatching2PresenceOptionData optData; } SceNpMatching2GrantRoomOwnerRequest;
typedef struct SceNpMatching2KickoutRoomMemberRequest { SceNpMatching2RoomId roomId; SceNpMatching2RoomMemberId target; SceNpMatching2BlockKickFlag blockKickFlag; uint8_t padding[1]; SceNpMatching2PresenceOptionData optData; } SceNpMatching2KickoutRoomMemberRequest;

typedef struct SceNpMatching2SearchRoomRequest {
    int32_t option;
    SceNpMatching2WorldId worldId;
    SceNpMatching2LobbyId lobbyId;
    SceNpMatching2RangeFilter rangeFilter;
    SceNpMatching2FlagAttr flagFilter;
    SceNpMatching2FlagAttr flagAttr;
    SceNpMatching2IntSearchFilter *intFilter ATTRIBUTE_PRXPTR;
    uint32_t intFilterNum;
    SceNpMatching2BinSearchFilter *binFilter ATTRIBUTE_PRXPTR;
    uint32_t binFilterNum;
    SceNpMatching2AttributeId *attrId ATTRIBUTE_PRXPTR;
    uint32_t attrIdNum;
} SceNpMatching2SearchRoomRequest;

typedef struct SceNpMatching2SearchRoomResponse { SceNpMatching2Range range; SceNpMatching2RoomDataExternal *roomDataExternal ATTRIBUTE_PRXPTR; } SceNpMatching2SearchRoomResponse;
typedef struct SceNpMatching2SendRoomMessageRequest { SceNpMatching2RoomId roomId; SceNpMatching2CastType castType; uint8_t padding[3]; SceNpMatching2RoomMessageDestination dst; const void *msg ATTRIBUTE_PRXPTR; uint32_t msgLen; int32_t option; } SceNpMatching2SendRoomMessageRequest;
typedef SceNpMatching2SendRoomMessageRequest SceNpMatching2SendRoomChatMessageRequest;
typedef struct SceNpMatching2SendRoomChatMessageResponse { uint8_t filtered; } SceNpMatching2SendRoomChatMessageResponse;
typedef struct SceNpMatching2SetRoomDataInternalRequest { SceNpMatching2RoomId roomId; SceNpMatching2FlagAttr flagFilter; SceNpMatching2FlagAttr flagAttr; SceNpMatching2BinAttr *roomBinAttrInternal ATTRIBUTE_PRXPTR; uint32_t roomBinAttrInternalNum; SceNpMatching2RoomGroupPasswordConfig *passwordConfig ATTRIBUTE_PRXPTR; uint32_t passwordConfigNum; SceNpMatching2RoomPasswordSlotMask *passwordSlotMask ATTRIBUTE_PRXPTR; SceNpMatching2RoomMemberId *ownerPrivilegeRank ATTRIBUTE_PRXPTR; uint32_t ownerPrivilegeRankNum; uint8_t padding[4]; } SceNpMatching2SetRoomDataInternalRequest;
typedef struct SceNpMatching2GetRoomDataInternalRequest { SceNpMatching2RoomId roomId; const SceNpMatching2AttributeId *attrId ATTRIBUTE_PRXPTR; uint32_t attrIdNum; } SceNpMatching2GetRoomDataInternalRequest;
typedef struct SceNpMatching2GetRoomDataInternalResponse { SceNpMatching2RoomDataInternal *roomDataInternal ATTRIBUTE_PRXPTR; } SceNpMatching2GetRoomDataInternalResponse;
typedef struct SceNpMatching2SetRoomMemberDataInternalRequest { SceNpMatching2RoomId roomId; SceNpMatching2RoomMemberId memberId; SceNpMatching2TeamId teamId; uint8_t padding[5]; SceNpMatching2FlagAttr flagFilter; SceNpMatching2FlagAttr flagAttr; SceNpMatching2BinAttr *roomMemberBinAttrInternal ATTRIBUTE_PRXPTR; uint32_t roomMemberBinAttrInternalNum; } SceNpMatching2SetRoomMemberDataInternalRequest;
typedef struct SceNpMatching2GetRoomMemberDataInternalRequest { SceNpMatching2RoomId roomId; SceNpMatching2RoomMemberId memberId; uint8_t padding[6]; const SceNpMatching2AttributeId *attrId ATTRIBUTE_PRXPTR; uint32_t attrIdNum; } SceNpMatching2GetRoomMemberDataInternalRequest;
typedef struct SceNpMatching2GetRoomMemberDataInternalResponse { SceNpMatching2RoomMemberDataInternal *roomMemberDataInternal ATTRIBUTE_PRXPTR; } SceNpMatching2GetRoomMemberDataInternalResponse;
typedef struct SceNpMatching2SetSignalingOptParamRequest { SceNpMatching2RoomId roomId; SceNpMatching2SignalingOptParam sigOptParam; } SceNpMatching2SetSignalingOptParamRequest;
typedef struct SceNpMatching2GetLobbyInfoListRequest { SceNpMatching2WorldId worldId; SceNpMatching2RangeFilter rangeFilter; SceNpMatching2AttributeId *attrId ATTRIBUTE_PRXPTR; uint32_t attrIdNum; } SceNpMatching2GetLobbyInfoListRequest;
typedef struct SceNpMatching2GetLobbyInfoListResponse { SceNpMatching2Range range; SceNpMatching2LobbyDataExternal *lobbyDataExternal ATTRIBUTE_PRXPTR; } SceNpMatching2GetLobbyInfoListResponse;
typedef struct SceNpMatching2JoinLobbyRequest { SceNpMatching2LobbyId lobbyId; SceNpMatching2JoinedSessionInfo *joinedSessionInfo ATTRIBUTE_PRXPTR; uint32_t joinedSessionInfoNum; SceNpMatching2BinAttr *lobbyMemberBinAttrInternal ATTRIBUTE_PRXPTR; uint32_t lobbyMemberBinAttrInternalNum; SceNpMatching2PresenceOptionData optData; uint8_t padding[4]; } SceNpMatching2JoinLobbyRequest;
typedef struct SceNpMatching2JoinLobbyResponse { SceNpMatching2LobbyDataInternal *lobbyDataInternal ATTRIBUTE_PRXPTR; } SceNpMatching2JoinLobbyResponse;
typedef struct SceNpMatching2LeaveLobbyRequest { SceNpMatching2LobbyId lobbyId; SceNpMatching2PresenceOptionData optData; uint8_t padding[4]; } SceNpMatching2LeaveLobbyRequest;
typedef struct SceNpMatching2SendLobbyChatMessageRequest { SceNpMatching2LobbyId lobbyId; SceNpMatching2CastType castType; uint8_t padding[3]; SceNpMatching2LobbyMessageDestination dst; const void *msg ATTRIBUTE_PRXPTR; uint32_t msgLen; int32_t option; } SceNpMatching2SendLobbyChatMessageRequest;
typedef struct SceNpMatching2SendLobbyChatMessageResponse { uint8_t filtered; } SceNpMatching2SendLobbyChatMessageResponse;
typedef struct SceNpMatching2SendLobbyInvitationRequest { SceNpMatching2LobbyId lobbyId; SceNpMatching2CastType castType; uint8_t padding[3]; SceNpMatching2LobbyMessageDestination dst; SceNpMatching2InvitationData invitationData; int32_t option; } SceNpMatching2SendLobbyInvitationRequest;
typedef struct SceNpMatching2SetLobbyMemberDataInternalRequest { SceNpMatching2LobbyId lobbyId; SceNpMatching2LobbyMemberId memberId; uint8_t padding1[2]; SceNpMatching2FlagAttr flagFilter; SceNpMatching2FlagAttr flagAttr; SceNpMatching2JoinedSessionInfo *joinedSessionInfo ATTRIBUTE_PRXPTR; uint32_t joinedSessionInfoNum; SceNpMatching2BinAttr *lobbyMemberBinAttrInternal ATTRIBUTE_PRXPTR; uint32_t lobbyMemberBinAttrInternalNum; uint8_t padding2[4]; } SceNpMatching2SetLobbyMemberDataInternalRequest;
typedef struct SceNpMatching2GetLobbyMemberDataInternalRequest { SceNpMatching2LobbyId lobbyId; SceNpMatching2LobbyMemberId memberId; uint8_t padding[6]; const SceNpMatching2AttributeId *attrId ATTRIBUTE_PRXPTR; uint32_t attrIdNum; } SceNpMatching2GetLobbyMemberDataInternalRequest;
typedef struct SceNpMatching2GetLobbyMemberDataInternalResponse { SceNpMatching2LobbyMemberDataInternal *lobbyMemberDataInternal ATTRIBUTE_PRXPTR; } SceNpMatching2GetLobbyMemberDataInternalResponse;
typedef struct SceNpMatching2GetLobbyMemberDataInternalListRequest { SceNpMatching2LobbyId lobbyId; SceNpMatching2LobbyMemberId *memberId ATTRIBUTE_PRXPTR; uint32_t memberIdNum; const SceNpMatching2AttributeId *attrId ATTRIBUTE_PRXPTR; uint32_t attrIdNum; uint8_t extendedData; uint8_t padding[7]; } SceNpMatching2GetLobbyMemberDataInternalListRequest;
typedef struct SceNpMatching2GetLobbyMemberDataInternalListResponse { SceNpMatching2LobbyMemberDataInternal *lobbyMemberDataInternal ATTRIBUTE_PRXPTR; uint32_t lobbyMemberDataInternalNum; } SceNpMatching2GetLobbyMemberDataInternalListResponse;
typedef struct SceNpMatching2SignalingGetPingInfoRequest { SceNpMatching2RoomId roomId; uint8_t reserved[16]; } SceNpMatching2SignalingGetPingInfoRequest;
typedef struct SceNpMatching2SignalingGetPingInfoResponse { SceNpMatching2ServerId serverId; uint8_t padding1[2]; SceNpMatching2WorldId worldId; SceNpMatching2RoomId roomId; uint32_t rtt; uint8_t reserved[20]; } SceNpMatching2SignalingGetPingInfoResponse;
typedef struct SceNpMatching2JoinProhibitiveRoomRequest { SceNpMatching2JoinRoomRequest joinParam; SceNpId *blockedUser ATTRIBUTE_PRXPTR; uint32_t blockedUserNum; } SceNpMatching2JoinProhibitiveRoomRequest;

int sceNpMatching2Init(uint32_t stackSize, int32_t priority);
int sceNpMatching2Init2(uint32_t stackSize, int32_t priority, SceNpMatching2UtilityInitParam *param);
int sceNpMatching2Term(void);
int sceNpMatching2Term2(void);
int sceNpMatching2CreateContext(const SceNpId *npId, const SceNpCommunicationId *commId, const SceNpCommunicationPassphrase *passPhrase, SceNpMatching2ContextId *ctxId, int32_t option);
int sceNpMatching2DestroyContext(SceNpMatching2ContextId ctxId);
int sceNpMatching2ContextStart(SceNpMatching2ContextId ctxId);
int sceNpMatching2ContextStartAsync(SceNpMatching2ContextId ctxId, uint32_t timeout);
int sceNpMatching2AbortContextStart(SceNpMatching2ContextId ctxId);
int sceNpMatching2ContextStop(SceNpMatching2ContextId ctxId);
int sceNpMatching2AbortRequest(SceNpMatching2ContextId ctxId, SceNpMatching2RequestId reqId);
int sceNpMatching2ClearEventData(SceNpMatching2ContextId ctxId, SceNpMatching2EventKey eventKey);
int sceNpMatching2GetEventData(SceNpMatching2ContextId ctxId, SceNpMatching2EventKey eventKey, void *buf, uint32_t bufLen);
int sceNpMatching2SetDefaultRequestOptParam(SceNpMatching2ContextId ctxId, const SceNpMatching2RequestOptParam *optParam);
int sceNpMatching2GetMemoryInfo(SceNpMatching2MemoryInfo *memInfo);
int sceNpMatching2GetCbQueueInfo(SceNpMatching2ContextId ctxId, SceNpMatching2CbQueueInfo *queueInfo);
int sceNpMatching2RegisterContextCallback(SceNpMatching2ContextId ctxId, SceNpMatching2ContextCallback cbFunc, void *cbFuncArg);
int sceNpMatching2RegisterLobbyEventCallback(SceNpMatching2ContextId ctxId, SceNpMatching2LobbyEventCallback cbFunc, void *cbFuncArg);
int sceNpMatching2RegisterLobbyMessageCallback(SceNpMatching2ContextId ctxId, SceNpMatching2LobbyMessageCallback cbFunc, void *cbFuncArg);
int sceNpMatching2RegisterRoomEventCallback(SceNpMatching2ContextId ctxId, SceNpMatching2RoomEventCallback cbFunc, void *cbFuncArg);
int sceNpMatching2RegisterRoomMessageCallback(SceNpMatching2ContextId ctxId, SceNpMatching2RoomMessageCallback cbFunc, void *cbFuncArg);
int sceNpMatching2RegisterSignalingCallback(SceNpMatching2ContextId ctxId, SceNpMatching2SignalingCallback cbFunc, void *cbFuncArg);
int sceNpMatching2CreateServerContext(SceNpMatching2ContextId ctxId, const SceNpMatching2CreateServerContextRequest *reqParam, const SceNpMatching2RequestOptParam *optParam, SceNpMatching2RequestId *assignedReqId);
int sceNpMatching2DeleteServerContext(SceNpMatching2ContextId ctxId, const SceNpMatching2DeleteServerContextRequest *reqParam, const SceNpMatching2RequestOptParam *optParam, SceNpMatching2RequestId *assignedReqId);
int sceNpMatching2GetServerInfo(SceNpMatching2ContextId ctxId, const SceNpMatching2GetServerInfoRequest *reqParam, const SceNpMatching2RequestOptParam *optParam, SceNpMatching2RequestId *assignedReqId);
int sceNpMatching2GetWorldInfoList(SceNpMatching2ContextId ctxId, const SceNpMatching2GetWorldInfoListRequest *reqParam, const SceNpMatching2RequestOptParam *optParam, SceNpMatching2RequestId *assignedReqId);
int sceNpMatching2SetUserInfo(SceNpMatching2ContextId ctxId, const SceNpMatching2SetUserInfoRequest *reqParam, const SceNpMatching2RequestOptParam *optParam, SceNpMatching2RequestId *assignedReqId);
int sceNpMatching2GetUserInfoList(SceNpMatching2ContextId ctxId, const SceNpMatching2GetUserInfoListRequest *reqParam, const SceNpMatching2RequestOptParam *optParam, SceNpMatching2RequestId *assignedReqId);
int sceNpMatching2GetClanLobbyId(SceNpMatching2ContextId ctxId, SceNpClanId clanId, SceNpMatching2LobbyId *lobbyId);
int sceNpMatching2CreateJoinRoom(SceNpMatching2ContextId ctxId, const SceNpMatching2CreateJoinRoomRequest *reqParam, const SceNpMatching2RequestOptParam *optParam, SceNpMatching2RequestId *assignedReqId);
int sceNpMatching2JoinRoom(SceNpMatching2ContextId ctxId, const SceNpMatching2JoinRoomRequest *reqParam, const SceNpMatching2RequestOptParam *optParam, SceNpMatching2RequestId *assignedReqId);
int sceNpMatching2JoinProhibitiveRoom(SceNpMatching2ContextId ctxId, const SceNpMatching2JoinProhibitiveRoomRequest *reqParam, const SceNpMatching2RequestOptParam *optParam, SceNpMatching2RequestId *assignedReqId);
int sceNpMatching2LeaveRoom(SceNpMatching2ContextId ctxId, const SceNpMatching2LeaveRoomRequest *reqParam, const SceNpMatching2RequestOptParam *optParam, SceNpMatching2RequestId *assignedReqId);
int sceNpMatching2GrantRoomOwner(SceNpMatching2ContextId ctxId, const SceNpMatching2GrantRoomOwnerRequest *reqParam, const SceNpMatching2RequestOptParam *optParam, SceNpMatching2RequestId *assignedReqId);
int sceNpMatching2KickoutRoomMember(SceNpMatching2ContextId ctxId, const SceNpMatching2KickoutRoomMemberRequest *reqParam, const SceNpMatching2RequestOptParam *optParam, SceNpMatching2RequestId *assignedReqId);
int sceNpMatching2SearchRoom(SceNpMatching2ContextId ctxId, const SceNpMatching2SearchRoomRequest *reqParam, const SceNpMatching2RequestOptParam *optParam, SceNpMatching2RequestId *assignedReqId);
int sceNpMatching2SendRoomMessage(SceNpMatching2ContextId ctxId, const SceNpMatching2SendRoomMessageRequest *reqParam, const SceNpMatching2RequestOptParam *optParam, SceNpMatching2RequestId *assignedReqId);
int sceNpMatching2SendRoomChatMessage(SceNpMatching2ContextId ctxId, const SceNpMatching2SendRoomChatMessageRequest *reqParam, const SceNpMatching2RequestOptParam *optParam, SceNpMatching2RequestId *assignedReqId);
int sceNpMatching2SetRoomDataExternal(SceNpMatching2ContextId ctxId, const SceNpMatching2SetRoomDataExternalRequest *reqParam, const SceNpMatching2RequestOptParam *optParam, SceNpMatching2RequestId *assignedReqId);
int sceNpMatching2GetRoomDataExternalList(SceNpMatching2ContextId ctxId, const SceNpMatching2GetRoomDataExternalListRequest *reqParam, const SceNpMatching2RequestOptParam *optParam, SceNpMatching2RequestId *assignedReqId);
int sceNpMatching2SetRoomDataInternal(SceNpMatching2ContextId ctxId, const SceNpMatching2SetRoomDataInternalRequest *reqParam, const SceNpMatching2RequestOptParam *optParam, SceNpMatching2RequestId *assignedReqId);
int sceNpMatching2GetRoomDataInternal(SceNpMatching2ContextId ctxId, const SceNpMatching2GetRoomDataInternalRequest *reqParam, const SceNpMatching2RequestOptParam *optParam, SceNpMatching2RequestId *assignedReqId);
int sceNpMatching2SetRoomMemberDataInternal(SceNpMatching2ContextId ctxId, const SceNpMatching2SetRoomMemberDataInternalRequest *reqParam, const SceNpMatching2RequestOptParam *optParam, SceNpMatching2RequestId *assignedReqId);
int sceNpMatching2GetRoomMemberDataInternal(SceNpMatching2ContextId ctxId, const SceNpMatching2GetRoomMemberDataInternalRequest *reqParam, const SceNpMatching2RequestOptParam *optParam, SceNpMatching2RequestId *assignedReqId);
int sceNpMatching2GetRoomMemberDataInternalLocal(SceNpMatching2ContextId ctxId, SceNpMatching2RoomId roomId, SceNpMatching2RoomMemberId memberId, const SceNpMatching2AttributeId *attrId, uint32_t attrIdNum, SceNpMatching2RoomMemberDataInternal *member, char *buf, uint32_t bufLen);
int sceNpMatching2GetRoomMemberDataExternalList(SceNpMatching2ContextId ctxId, const SceNpMatching2GetRoomMemberDataExternalListRequest *reqParam, const SceNpMatching2RequestOptParam *optParam, SceNpMatching2RequestId *assignedReqId);
int sceNpMatching2GetRoomMemberIdListLocal(SceNpMatching2ContextId ctxId, SceNpMatching2RoomId roomId, int32_t sortMethod, SceNpMatching2RoomMemberId *memberId, uint32_t memberIdNum);
int sceNpMatching2GetRoomPasswordLocal(SceNpMatching2ContextId ctxId, SceNpMatching2RoomId roomId, uint8_t *withPassword, SceNpMatching2SessionPassword *roomPassword);
int sceNpMatching2GetRoomSlotInfoLocal(SceNpMatching2ContextId ctxId, SceNpMatching2RoomId roomId, SceNpMatching2RoomSlotInfo *roomSlotInfo);
int sceNpMatching2JoinLobby(SceNpMatching2ContextId ctxId, const SceNpMatching2JoinLobbyRequest *reqParam, const SceNpMatching2RequestOptParam *optParam, SceNpMatching2RequestId *assignedReqId);
int sceNpMatching2LeaveLobby(SceNpMatching2ContextId ctxId, const SceNpMatching2LeaveLobbyRequest *reqParam, const SceNpMatching2RequestOptParam *optParam, SceNpMatching2RequestId *assignedReqId);
int sceNpMatching2SendLobbyChatMessage(SceNpMatching2ContextId ctxId, const SceNpMatching2SendLobbyChatMessageRequest *reqParam, const SceNpMatching2RequestOptParam *optParam, SceNpMatching2RequestId *assignedReqId);
int sceNpMatching2SendLobbyInvitation(SceNpMatching2ContextId ctxId, const SceNpMatching2SendLobbyInvitationRequest *reqParam, const SceNpMatching2RequestOptParam *optParam, SceNpMatching2RequestId *assignedReqId);
int sceNpMatching2SetLobbyMemberDataInternal(SceNpMatching2ContextId ctxId, const SceNpMatching2SetLobbyMemberDataInternalRequest *reqParam, const SceNpMatching2RequestOptParam *optParam, SceNpMatching2RequestId *assignedReqId);
int sceNpMatching2GetLobbyMemberDataInternal(SceNpMatching2ContextId ctxId, const SceNpMatching2GetLobbyMemberDataInternalRequest *reqParam, const SceNpMatching2RequestOptParam *optParam, SceNpMatching2RequestId *assignedReqId);
int sceNpMatching2GetLobbyMemberDataInternalList(SceNpMatching2ContextId ctxId, const SceNpMatching2GetLobbyMemberDataInternalListRequest *reqParam, const SceNpMatching2RequestOptParam *optParam, SceNpMatching2RequestId *assignedReqId);
int sceNpMatching2GetLobbyInfoList(SceNpMatching2ContextId ctxId, const SceNpMatching2GetLobbyInfoListRequest *reqParam, const SceNpMatching2RequestOptParam *optParam, SceNpMatching2RequestId *assignedReqId);
int sceNpMatching2GetLobbyMemberIdListLocal(SceNpMatching2ContextId ctxId, SceNpMatching2LobbyId lobbyId, SceNpMatching2LobbyMemberId *memberId, uint32_t memberIdNum, SceNpMatching2LobbyMemberId *me);
int sceNpMatching2GetServerIdListLocal(SceNpMatching2ContextId ctxId, SceNpMatching2ServerId *serverId, uint32_t serverIdNum);
int sceNpMatching2SetSignalingOptParam(SceNpMatching2ContextId ctxId, const SceNpMatching2SetSignalingOptParamRequest *reqParam, const SceNpMatching2RequestOptParam *optParam, SceNpMatching2RequestId *assignedReqId);
int sceNpMatching2GetSignalingOptParamLocal(SceNpMatching2ContextId ctxId, SceNpMatching2RoomId roomId, SceNpMatching2SignalingOptParam *signalingOptParam);
int sceNpMatching2SignalingGetPingInfo(SceNpMatching2ContextId ctxId, const SceNpMatching2SignalingGetPingInfoRequest *reqParam, const SceNpMatching2RequestOptParam *optParam, SceNpMatching2RequestId *assignedReqId);
int sceNpMatching2SignalingGetConnectionStatus(SceNpMatching2ContextId ctxId, SceNpMatching2RoomId roomId, SceNpMatching2RoomMemberId memberId, int32_t *connStatus, struct in_addr *peerAddr, in_port_t *peerPort);
int sceNpMatching2SignalingGetConnectionInfo(SceNpMatching2ContextId ctxId, SceNpMatching2RoomId roomId, SceNpMatching2RoomMemberId memberId, int32_t code, SceNpSignalingConnectionInfo *connInfo);
int sceNpMatching2SignalingGetCtxOpt(SceNpMatching2ContextId ctxId, int32_t optname, int32_t *optval);
int sceNpMatching2SignalingSetCtxOpt(SceNpMatching2ContextId ctxId, int32_t optname, int32_t optval);
int sceNpMatching2SignalingGetLocalNetInfo(SceNpMatching2SignalingNetInfo *netinfo);
int sceNpMatching2SignalingGetPeerNetInfo(SceNpMatching2ContextId ctxId, SceNpMatching2RoomId roomId, SceNpMatching2RoomMemberId roomMemberId, SceNpMatching2SignalingRequestId *reqId);
int sceNpMatching2SignalingGetPeerNetInfoResult(SceNpMatching2ContextId ctxId, SceNpMatching2SignalingRequestId reqId, SceNpMatching2SignalingNetInfo *netinfo);
int sceNpMatching2SignalingCancelPeerNetInfo(SceNpMatching2ContextId ctxId, SceNpMatching2SignalingRequestId reqId);

#ifdef __cplusplus
}
#endif

#endif /* __PS3DK_CELL_NP2_MATCHING2_H__ */
