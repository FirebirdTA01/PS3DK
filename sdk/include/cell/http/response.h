#ifndef __PS3DK_CELL_HTTP_RESPONSE_H__
#define __PS3DK_CELL_HTTP_RESPONSE_H__

#include <stddef.h>
#include <stdint.h>

#include <cell/http/init.h>

#ifdef __cplusplus
extern "C" {
#endif

/* HTTP response status codes. */
#define CELL_HTTP_STATUS_CODE_Found                      CELL_HTTP_STATUS_CODE_Moved_Temporarily
#define CELL_HTTP_STATUS_CODE_Continue                   (100)
#define CELL_HTTP_STATUS_CODE_Switching_Protocols        (101)
#define CELL_HTTP_STATUS_CODE_Processing                 (102)
#define CELL_HTTP_STATUS_CODE_OK                         (200)
#define CELL_HTTP_STATUS_CODE_Created                    (201)
#define CELL_HTTP_STATUS_CODE_Accepted                   (202)
#define CELL_HTTP_STATUS_CODE_NonAuthoritive_Information (203)
#define CELL_HTTP_STATUS_CODE_No_Content                 (204)
#define CELL_HTTP_STATUS_CODE_Reset_Content              (205)
#define CELL_HTTP_STATUS_CODE_Partial_Content            (206)
#define CELL_HTTP_STATUS_CODE_MultiStatus                (207)
#define CELL_HTTP_STATUS_CODE_Multiple_Choices           (300)
#define CELL_HTTP_STATUS_CODE_Moved_Permanently          (301)
#define CELL_HTTP_STATUS_CODE_Moved_Temporarily          (302)
#define CELL_HTTP_STATUS_CODE_See_Other                  (303)
#define CELL_HTTP_STATUS_CODE_Not_Modified               (304)
#define CELL_HTTP_STATUS_CODE_Use_Proxy                  (305)
#define CELL_HTTP_STATUS_CODE_Temporary_Redirect         (307)
#define CELL_HTTP_STATUS_CODE_Bad_Request                (400)
#define CELL_HTTP_STATUS_CODE_Unauthorized               (401)
#define CELL_HTTP_STATUS_CODE_Payment_Required           (402)
#define CELL_HTTP_STATUS_CODE_Forbidden                  (403)
#define CELL_HTTP_STATUS_CODE_Not_Found                  (404)
#define CELL_HTTP_STATUS_CODE_Method_Not_Allowed         (405)
#define CELL_HTTP_STATUS_CODE_Not_Acceptable             (406)
#define CELL_HTTP_STATUS_CODE_Proxy_Authentication_Required (407)
#define CELL_HTTP_STATUS_CODE_Request_Timeout            (408)
#define CELL_HTTP_STATUS_CODE_Conflict                   (409)
#define CELL_HTTP_STATUS_CODE_Gone                       (410)
#define CELL_HTTP_STATUS_CODE_Length_Required            (411)
#define CELL_HTTP_STATUS_CODE_Precondition_Failed        (412)
#define CELL_HTTP_STATUS_CODE_Request_Entity_Too_Large   (413)
#define CELL_HTTP_STATUS_CODE_RequestURI_Too_Long        (414)
#define CELL_HTTP_STATUS_CODE_Unsupported_Media_Type     (415)
#define CELL_HTTP_STATUS_CODE_Requested_Range_Not_Satisfiable (416)
#define CELL_HTTP_STATUS_CODE_Expectation_Failed         (417)
#define CELL_HTTP_STATUS_CODE_Unprocessable_Entity       (422)
#define CELL_HTTP_STATUS_CODE_Locked                     (423)
#define CELL_HTTP_STATUS_CODE_Failed_Dependency          (424)
#define CELL_HTTP_STATUS_CODE_Upgrade_Required           (426)
#define CELL_HTTP_STATUS_CODE_Internal_Server_Error      (500)
#define CELL_HTTP_STATUS_CODE_Not_Implemented            (501)
#define CELL_HTTP_STATUS_CODE_Bad_Gateway                (502)
#define CELL_HTTP_STATUS_CODE_Service_Unavailable        (503)
#define CELL_HTTP_STATUS_CODE_Gateway_Timeout            (504)
#define CELL_HTTP_STATUS_CODE_HTTP_Version_Not_Supported (505)
#define CELL_HTTP_STATUS_CODE_Insufficient_Storage       (507)

int cellHttpResponseGetContentLength(CellHttpTransId transId,
                                     uint64_t *length);
int cellHttpResponseGetStatusCode(CellHttpTransId transId, int32_t *code);
int cellHttpResponseGetAllHeaders(CellHttpTransId transId,
                                  CellHttpHeaderPtr *headers, size_t *items,
                                  void *pool, size_t poolSize,
                                  size_t *required);
int cellHttpResponseGetHeader(CellHttpTransId transId, CellHttpHeader *header,
                              const char *name, void *pool, size_t poolSize,
                              size_t *required);
int cellHttpResponseGetStatusLine(CellHttpTransId transId,
                                  CellHttpStatusLine *status, void *pool,
                                  size_t poolSize, size_t *required);

#ifdef __cplusplus
}
#endif

#endif /* __PS3DK_CELL_HTTP_RESPONSE_H__ */
