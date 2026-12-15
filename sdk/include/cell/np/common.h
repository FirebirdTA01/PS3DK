#ifndef __PS3DK_CELL_NP_COMMON_H__
#define __PS3DK_CELL_NP_COMMON_H__

#include <cell/np/error.h>
#include <cell/rtc.h>
#include <ppu-types.h>
#include <stdint.h>
#include <stddef.h>
#include <string.h>    /* memcpy, for the subject accessors */
#include <sys/sys_types.h>

#ifndef ATTRIBUTE_PRXPTR
#define ATTRIBUTE_PRXPTR
#endif

#ifdef __cplusplus
extern "C" {
#endif

#define SCE_NET_NP_ONLINEID_MIN_LENGTH 3
#define SCE_NET_NP_ONLINEID_MAX_LENGTH 16
#define SCE_NET_NP_ONLINENAME_MAX_LENGTH 48
#define SCE_NET_NP_AVATAR_URL_MAX_LENGTH 127
#define SCE_NET_NP_ABOUT_ME_MAX_LENGTH 63
#define SCE_NET_NP_AVATAR_IMAGE_MAX_SIZE_LARGE (200U * 1024U)
#define SCE_NET_NP_AVATAR_IMAGE_MAX_SIZE_MIDDLE (100U * 1024U)
#define SCE_NET_NP_AVATAR_IMAGE_MAX_SIZE_SMALL (10U * 1024U)
#define SCE_NET_NP_AVATAR_IMAGE_MAX_SIZE SCE_NET_NP_AVATAR_IMAGE_MAX_SIZE_LARGE

#define SCE_NP_COMMUNICATION_ID_LENGTH 9
#define SCE_NP_COMMUNICATION_PASSPHRASE_SIZE 128
#define SCE_NP_COMMUNICATION_PASSPHRASE_LENGTH SCE_NP_COMMUNICATION_PASSPHRASE_SIZE
#define SCE_NET_NP_COMMUNICATION_PASSPHRASE_SIZE SCE_NP_COMMUNICATION_PASSPHRASE_SIZE
#define SCE_NP_COMMUNICATION_SIGNATURE_SIZE 160
#define SCE_NP_COMMUNICATION_SIGNATURE_LENGTH SCE_NP_COMMUNICATION_SIGNATURE_SIZE
#define SCE_NP_TITLE_SECRET_SIZE 128

#define SCE_NP_TICKET_MAX_SIZE 65536
#define SCE_NP_TICKET_SERIAL_ID_SIZE 20
#define SCE_NP_SUBJECT_REGION_SIZE 4
#define SCE_NP_SUBJECT_DOMAIN_SIZE 4
#define SCE_NP_SERVICE_ID_SIZE 24
#define SCE_NP_ENTITLEMENT_ID_SIZE 32
#define SCE_NP_COOKIE_MAX_SIZE 1024
#define SCE_NP_TICKET_PARAM_DATA_LEN 256

#define SCE_NP_CLANS_CLAN_NAME_MAX_LENGTH 64
#define SCE_NP_CLANS_CLAN_TAG_MAX_LENGTH 8
#define SCE_NP_CLANS_CLAN_DESCRIPTION_MAX_LENGTH 255

#define SCE_NP_ERROR_NOT_INITIALIZED            0x8002aa01
#define SCE_NP_ERROR_ALREADY_INITIALIZED        0x8002aa02
#define SCE_NP_ERROR_INVALID_ARGUMENT           0x8002aa03
#define SCE_NP_ERROR_OUT_OF_MEMORY              0x8002aa04
#define SCE_NP_ERROR_ID_NO_SPACE                0x8002aa05
#define SCE_NP_ERROR_ID_NOT_FOUND               0x8002aa06
#define SCE_NP_ERROR_SESSION_RUNNING            0x8002aa07
#define SCE_NP_ERROR_LOGINID_ALREADY_EXISTS     0x8002aa08
#define SCE_NP_ERROR_INVALID_TICKET_SIZE        0x8002aa09
#define SCE_NP_ERROR_INVALID_STATE              0x8002aa0a
#define SCE_NP_ERROR_ABORTED                    0x8002aa0b
#define SCE_NP_ERROR_OFFLINE                    0x8002aa0c
#define SCE_NP_ERROR_VARIANT_ACCOUNT_ID         0x8002aa0d
#define SCE_NP_ERROR_GET_CLOCK                  0x8002aa0e
#define SCE_NP_ERROR_INSUFFICIENT_BUFFER        0x8002aa0f
#define SCE_NP_ERROR_EXPIRED_TICKET             0x8002aa10
#define SCE_NP_ERROR_TICKET_PARAM_NOT_FOUND     0x8002aa11
#define SCE_NP_ERROR_UNSUPPORTED_TICKET_VERSION 0x8002aa12
#define SCE_NP_ERROR_TICKET_STATUS_CODE_INVALID 0x8002aa13
#define SCE_NP_ERROR_INVALID_TICKET_VERSION     0x8002aa14
#define SCE_NP_ERROR_ALREADY_USED               0x8002aa15
#define SCE_NP_ERROR_DIFFERENT_USER             0x8002aa16
#define SCE_NP_ERROR_ALREADY_DONE               0x8002aa17
#define SCE_NP_ERROR_INTERNAL                   0x8002aaff

#define CELL_NP_ERROR_NOT_INITIALIZED     SCE_NP_ERROR_NOT_INITIALIZED
#define CELL_NP_ERROR_ALREADY_INITIALIZED SCE_NP_ERROR_ALREADY_INITIALIZED
#define CELL_NP_ERROR_INVALID_ARGUMENT    SCE_NP_ERROR_INVALID_ARGUMENT
#define CELL_NP_ERROR_OUT_OF_MEMORY       SCE_NP_ERROR_OUT_OF_MEMORY

typedef int SceNpPlatformType;

#define SCE_NP_PLATFORM_TYPE_NONE 0
#define SCE_NP_PLATFORM_TYPE_PS3  1
#define SCE_NP_PLATFORM_TYPE_VITA 2
#define SCE_NP_PLATFORM_TYPE_PS4  3

typedef struct SceNpOnlineId {
    char data[SCE_NET_NP_ONLINEID_MAX_LENGTH];
    char term;
    char dummy[3];
} SceNpOnlineId;

typedef SceNpOnlineId SceNpPsHandle;

typedef struct SceNpId {
    SceNpOnlineId handle;
    uint8_t opt[8];
    uint8_t reserved[8];
} SceNpId;

typedef struct SceNpCommunicationId {
    char data[SCE_NP_COMMUNICATION_ID_LENGTH];
    char term;
    uint8_t num;
    char dummy;
} SceNpCommunicationId;

typedef SceNpCommunicationId SceNpTitleId;

typedef struct SceNpCommunicationPassphrase {
    uint8_t data[SCE_NP_COMMUNICATION_PASSPHRASE_SIZE];
} SceNpCommunicationPassphrase;

typedef struct SceNpCommunicationSignature {
    uint8_t data[SCE_NP_COMMUNICATION_SIGNATURE_SIZE];
} SceNpCommunicationSignature;

typedef struct SceNpTitleSecret {
    uint8_t data[SCE_NP_TITLE_SECRET_SIZE];
} SceNpTitleSecret;

typedef struct SceNpOnlineName {
    char data[SCE_NET_NP_ONLINENAME_MAX_LENGTH];
    char term;
    char padding[3];
} SceNpOnlineName;

typedef SceNpOnlineName SceNpSubHandle;

typedef struct SceNpAvatarUrl {
    char data[SCE_NET_NP_AVATAR_URL_MAX_LENGTH];
    char term;
} SceNpAvatarUrl;

typedef struct SceNpUserInfo {
    SceNpId userId;
    SceNpOnlineName name;
    SceNpAvatarUrl icon;
} SceNpUserInfo;

typedef struct SceNpUserInfo2 {
    SceNpId npId;
    SceNpOnlineName *onlineName ATTRIBUTE_PRXPTR;
    SceNpAvatarUrl *avatarUrl ATTRIBUTE_PRXPTR;
} SceNpUserInfo2;

typedef struct SceNpLobbyId {
    uint8_t opt[28];
    uint8_t reserved[8];
} SceNpLobbyId;

typedef struct SceNpRoomId {
    uint8_t opt[28];
    uint8_t reserved[8];
} SceNpRoomId;

typedef struct SceNpMyLanguages {
    int32_t language1;
    int32_t language2;
    int32_t language3;
    uint8_t padding[4];
} SceNpMyLanguages;

typedef struct SceNpAvatarImage {
    uint8_t data[SCE_NET_NP_AVATAR_IMAGE_MAX_SIZE];
    uint32_t size;
    uint8_t reserved[12];
} SceNpAvatarImage;

typedef struct SceNpAboutMe {
    char data[SCE_NET_NP_ABOUT_ME_MAX_LENGTH];
    char term;
} SceNpAboutMe;

typedef struct SceNpManagerCacheParam {
    uint32_t size;
    SceNpOnlineId onlineId;
    SceNpId npId;
    SceNpOnlineName onlineName;
    SceNpAvatarUrl avatarUrl;
} SceNpManagerCacheParam;

typedef struct SceNpCountryCode {
    char data[2];
    char term;
    char padding[1];
} SceNpCountryCode;

typedef struct SceNpDate {
    uint16_t year;
    uint8_t month;
    uint8_t day;
} SceNpDate;

typedef int64_t SceNpTime;

#ifndef __PS3DK_CELL_NP_CLAN_ID_TYPE_DEFINED__
#define __PS3DK_CELL_NP_CLAN_ID_TYPE_DEFINED__
typedef uint32_t SceNpClanId;
#endif

typedef struct SceNpTicketVersion {
    uint16_t major;
    uint16_t minor;
} SceNpTicketVersion;

typedef union SceNpTicketParam {
    int32_t i32;
    int64_t i64;
    uint32_t u32;
    uint64_t u64;
    SceNpDate date;
    uint8_t data[SCE_NP_TICKET_PARAM_DATA_LEN];
} SceNpTicketParam;

typedef enum SceNpTicketParamId {
    SCE_NP_TICKET_PARAM_SERIAL_ID = 0,
    SCE_NP_TICKET_PARAM_ISSUER_ID,
    SCE_NP_TICKET_PARAM_ISSUED_DATE,
    SCE_NP_TICKET_PARAM_EXPIRE_DATE,
    SCE_NP_TICKET_PARAM_SUBJECT_ACCOUNT_ID,
    SCE_NP_TICKET_PARAM_SUBJECT_ONLINE_ID,
    SCE_NP_TICKET_PARAM_SUBJECT_REGION,
    SCE_NP_TICKET_PARAM_SUBJECT_DOMAIN,
    SCE_NP_TICKET_PARAM_SERVICE_ID,
    SCE_NP_TICKET_PARAM_SUBJECT_STATUS,
    SCE_NP_TICKET_PARAM_STATUS_DURATION,
    SCE_NP_TICKET_PARAM_SUBJECT_DOB,
    SCE_NP_TICKET_PARAM_MAX
} SceNpTicketParamId;

typedef struct SceNpEntitlementId {
    uint8_t data[SCE_NP_ENTITLEMENT_ID_SIZE];
} SceNpEntitlementId;

typedef enum SceNpEntitlementType {
    SCE_NP_ENTITLEMENT_TYPE_NON_CONSUMABLE = 0,
    SCE_NP_ENTITLEMENT_TYPE_CONSUMABLE = 1
} SceNpEntitlementType;

typedef struct SceNpEntitlement {
    SceNpEntitlementId id;
    SceNpTime created_date;
    SceNpTime expire_date;
    uint32_t type;
    int32_t remaining_count;
    uint32_t consumed_count;
    uint8_t padding[4];
} SceNpEntitlement;

typedef enum SceNpAvatarSizeType {
    SCE_NP_AVATAR_SIZE_LARGE = 0,
    SCE_NP_AVATAR_SIZE_MIDDLE = 1,
    SCE_NP_AVATAR_SIZE_SMALL = 2
} SceNpAvatarSizeType;

/* Alternative names for the lengths above. */
#ifndef SCE_NET_NP_PSHANDLE_MIN_LENGTH
#define SCE_NET_NP_PSHANDLE_MIN_LENGTH   SCE_NET_NP_ONLINEID_MIN_LENGTH
#define SCE_NET_NP_PSHANDLE_MAX_LENGTH   SCE_NET_NP_ONLINEID_MAX_LENGTH
#define SCE_NET_NP_SUBHANDLE_MAX_LENGTH  SCE_NET_NP_ONLINENAME_MAX_LENGTH
#define SCE_NET_NP_ICON_URL_MAX_LENGTH   SCE_NET_NP_AVATAR_URL_MAX_LENGTH
#endif
typedef struct SceNpAvatarUrl SceNpUserIcon;

/* Title small storage sizes. */
#ifndef SCE_NP_TSS_MAX_SIZE
#define SCE_NP_TSS_MAX_SIZE              (64 * 1024U)
#define SCE_NP_TSS_EXTRA_SLOT_MAX_SIZE   (4 * 1024 * 1024U)
#define SCE_NET_NP_TSS_MAX_SIZE          SCE_NP_TSS_MAX_SIZE
#endif

/* Structure versions the NP utility functions expect. */
#ifndef SCE_NP_UTIL_NPID_VERSION
#define SCE_NP_UTIL_NPID_VERSION         1
#define SCE_NP_UTIL_NPLOBBYID_VERSION    1
#define SCE_NP_UTIL_NPROOMID_VERSION     1
#endif

/* Languages, as NP reports a user's or a ticket's language. */
#ifndef SCE_NP_LANG_JAPANESE
#define SCE_NP_LANG_JAPANESE        0
#define SCE_NP_LANG_ENGLISH_US      1
#define SCE_NP_LANG_FRENCH          2
#define SCE_NP_LANG_SPANISH         3
#define SCE_NP_LANG_GERMAN          4
#define SCE_NP_LANG_ITALIAN         5
#define SCE_NP_LANG_DUTCH           6
#define SCE_NP_LANG_PORTUGUESE_PT   7
#define SCE_NP_LANG_RUSSIAN         8
#define SCE_NP_LANG_KOREAN          9
#define SCE_NP_LANG_CHINESE_T       10   /* traditional */
#define SCE_NP_LANG_CHINESE_S       11   /* simplified */
#define SCE_NP_LANG_FINNISH         12
#define SCE_NP_LANG_SWEDISH         13
#define SCE_NP_LANG_DANISH          14
#define SCE_NP_LANG_NORWEGIAN       15
#define SCE_NP_LANG_POLISH          16
#define SCE_NP_LANG_PORTUGUESE_BR   17
#define SCE_NP_LANG_ENGLISH_GB      18
#define SCE_NP_LANG_TURKISH         19
#define SCE_NP_LANG_SPANISH_LA      20
#define SCE_NP_LANG_ARABIC          21
#define SCE_NP_LANG_FRENCH_CA       22
#define SCE_NP_LANG_ENGLISH         SCE_NP_LANG_ENGLISH_US    /* older name */
#define SCE_NP_LANG_PORTUGUESE      SCE_NP_LANG_PORTUGUESE_PT /* older name */
#endif

#ifndef SCE_NP_FRIEND_MAX_NUM
#define SCE_NP_FRIEND_MAX_NUM       100
#endif
#ifndef SCE_NP_PORT
#define SCE_NP_PORT                 3658   /* NP's registered port */
#endif

/* Reading a ticket's subject fields (sceNpManagerGetTicketParam): the
 * online id, the status word (age, suspension, chat restriction, content
 * rating) and the region (two-letter country code, language). */
#ifndef SCE_NP_SUBJECT_STATUS_GET_AGE
#define SCE_NP_SUBJECT_ONLINE_ID_GET_ONLINE_ID(raw, onlineid) do { memcpy((onlineid)->data, (raw), SCE_NET_NP_ONLINEID_MAX_LENGTH);      (onlineid)->term = '\0'; } while (0)
#define SCE_NP_SUBJECT_STATUS_GET_AGE(u32)           (((u32) >> 24) & 0x7f)
#define SCE_NP_SUBJECT_STATUS_IS_SUSPENDED(u32)      ((u32) & 0x80)
#define SCE_NP_SUBJECT_STATUS_IS_CHAT_DISABLED(u32)  ((u32) & 0x100)
#define SCE_NP_SUBJECT_STATUS_CONTENT_RATING(u32)    ((u32) & 0x200)
#define SCE_NP_SUBJECT_REGION_GET_COUNTRY_CODE(raw, cc) do { (cc)->data[0] = ((const char *)(raw))[0];      (cc)->data[1] = ((const char *)(raw))[1];      (cc)->term = '\0'; } while (0)
#define SCE_NP_SUBJECT_REGION_GET_LANGUAGE_CODE(raw)  (((const uint8_t *)(raw))[3])
#endif

#ifdef __cplusplus
}
#endif

#endif /* __PS3DK_CELL_NP_COMMON_H__ */
