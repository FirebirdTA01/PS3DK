/* <cell/console/plugins/variable_tracker.h> - console variables: application
 * values a host can list and change through the control console's "print",
 * "set" and "_dump_variables" commands.  Part of libcontrol_console_ppu.
 *
 * Variables live in groups (an optional namespace prefixes the names of a
 * group's variables, "ns.name").  The console reads and writes the variable's
 * own storage, from the thread that calls cellConsolePoll.  A validated
 * variable's validator sees each new value before it is stored and returns 0
 * to refuse it.
 *
 * Add functions return the new group or variable id (1, 2, ...) or an error
 * code (see <cell/control_console.h>). */
#ifndef CELL_CONSOLE_PLUGINS_VARIABLE_TRACKER_H
#define CELL_CONSOLE_PLUGINS_VARIABLE_TRACKER_H

#include <stdint.h>
#include <cell/control_console.h>

#ifdef __cplusplus
extern "C" {
#endif

#define CELL_CONSOLE_MAX_GROUPS                        128
#define CELL_CONSOLE_MAX_VARIABLES                     1024
#define CELL_CONSOLE_MAX_VARIABLE_NAME_LENGTH          128
#define CELL_CONSOLE_MAX_VARIABLE_GROUP_NAME_LENGTH    128
#define CELL_CONSOLE_MAX_VARIABLE_NAMESPACE_LENGTH     128
#define CELL_CONSOLE_MAX_VARIABLE_DESCRIPTION_LENGTH   512

typedef unsigned char CellConsoleBoolean;

typedef enum CellConsoleVariableTypes {
	CELL_CONSOLE_VARIABLE_INT8 = 0,
	CELL_CONSOLE_VARIABLE_UINT8 = 1,
	CELL_CONSOLE_VARIABLE_INT16 = 2,
	CELL_CONSOLE_VARIABLE_UINT16 = 3,
	CELL_CONSOLE_VARIABLE_INT32 = 4,
	CELL_CONSOLE_VARIABLE_UINT32 = 5,
	CELL_CONSOLE_VARIABLE_INT64 = 6,
	CELL_CONSOLE_VARIABLE_UINT64 = 7,
	CELL_CONSOLE_VARIABLE_FLOAT = 8,
	CELL_CONSOLE_VARIABLE_DOUBLE = 9,
	CELL_CONSOLE_VARIABLE_BOOL = 10,
	CELL_CONSOLE_VARIABLE_STRING = 11
} CellConsoleVariableTypes;

/* A value of any variable type (8 bytes, 8-aligned); pc is the new text of a
 * string variable. */
typedef union CellConsoleVariableValueUnion {
	int8_t i8;
	uint8_t ui8;
	int16_t i16;
	uint16_t ui16;
	int32_t i32;
	uint32_t ui32;
	int64_t i64;
	uint64_t ui64;
	float f;
	double d;
	CellConsoleBoolean b;
	char *pc;
} CellConsoleVariableValueUnion;

/* Return nonzero to accept the new value, 0 to refuse it. */
typedef int (*CellConsoleVariableValidate)(CellConsoleVariableTypes type, CellConsoleVariableValueUnion value,
                                           void *pvVariableAddress, void *pvPrivateData);

/* Parameter block for cellConsoleVariableValidateNumeric, in the variable's
 * own type: accept m_min <= value <= m_max and, when m_multiple is not 0, a
 * value that is a multiple of m_multiple. */
typedef struct CellConsoleVariableValidateNumericParam {
	CellConsoleVariableValueUnion m_min;
	CellConsoleVariableValueUnion m_max;
	CellConsoleVariableValueUnion m_multiple;
} CellConsoleVariableValidateNumericParam;

/* A ready-made validator: pvPrivateData points at a
 * CellConsoleVariableValidateNumericParam.  Returns 1 (valid) or 0 (invalid,
 * also for a string variable or a NULL parameter block). */
int cellConsoleVariableValidateNumeric(CellConsoleVariableTypes type, CellConsoleVariableValueUnion value,
                                       void *pvVariableAddress, void *pvPrivateData);

/* ---- groups ---------------------------------------------------------------- */
unsigned int cellConsoleVariableAddGroup(const char *pcGroupName);
unsigned int cellConsoleVariableAddGroupWithNamespace(const char *pcGroupName, const char *pcNamespace);
/* Remove a group that holds no variables. */
unsigned int cellConsoleVariableRemoveGroup(unsigned int uiGroup);

/* ---- variables ---------------------------------------------------------------
 * uiGroup 0 puts the variable in the always-present "(uncategorized)" group. */
unsigned int cellConsoleVariableAddInt8(unsigned int uiGroup, const char *pcName, const char *pcDescription, int8_t *pVariable);
unsigned int cellConsoleVariableAddUInt8(unsigned int uiGroup, const char *pcName, const char *pcDescription, uint8_t *pVariable);
unsigned int cellConsoleVariableAddInt16(unsigned int uiGroup, const char *pcName, const char *pcDescription, int16_t *pVariable);
unsigned int cellConsoleVariableAddUInt16(unsigned int uiGroup, const char *pcName, const char *pcDescription, uint16_t *pVariable);
unsigned int cellConsoleVariableAddInt32(unsigned int uiGroup, const char *pcName, const char *pcDescription, int32_t *pVariable);
unsigned int cellConsoleVariableAddUInt32(unsigned int uiGroup, const char *pcName, const char *pcDescription, uint32_t *pVariable);
unsigned int cellConsoleVariableAddInt64(unsigned int uiGroup, const char *pcName, const char *pcDescription, int64_t *pVariable);
unsigned int cellConsoleVariableAddUInt64(unsigned int uiGroup, const char *pcName, const char *pcDescription, uint64_t *pVariable);
unsigned int cellConsoleVariableAddFloat(unsigned int uiGroup, const char *pcName, const char *pcDescription, float *pVariable);
unsigned int cellConsoleVariableAddDouble(unsigned int uiGroup, const char *pcName, const char *pcDescription, double *pVariable);
unsigned int cellConsoleVariableAddBool(unsigned int uiGroup, const char *pcName, const char *pcDescription, CellConsoleBoolean *pVariable);
/* uiCapacity is the size of the buffer, including its terminating NUL. */
unsigned int cellConsoleVariableAddString(unsigned int uiGroup, const char *pcName, const char *pcDescription, char *pcVariable,
                                          unsigned int uiCapacity);

unsigned int cellConsoleVariableAddValidatedInt8(unsigned int uiGroup, const char *pcName, const char *pcDescription,
                                                 int8_t *pVariable, CellConsoleVariableValidate validate, void *pvPrivateData);
unsigned int cellConsoleVariableAddValidatedUInt8(unsigned int uiGroup, const char *pcName, const char *pcDescription,
                                                  uint8_t *pVariable, CellConsoleVariableValidate validate, void *pvPrivateData);
unsigned int cellConsoleVariableAddValidatedInt16(unsigned int uiGroup, const char *pcName, const char *pcDescription,
                                                  int16_t *pVariable, CellConsoleVariableValidate validate, void *pvPrivateData);
unsigned int cellConsoleVariableAddValidatedUInt16(unsigned int uiGroup, const char *pcName, const char *pcDescription,
                                                   uint16_t *pVariable, CellConsoleVariableValidate validate, void *pvPrivateData);
unsigned int cellConsoleVariableAddValidatedInt32(unsigned int uiGroup, const char *pcName, const char *pcDescription,
                                                  int32_t *pVariable, CellConsoleVariableValidate validate, void *pvPrivateData);
unsigned int cellConsoleVariableAddValidatedUInt32(unsigned int uiGroup, const char *pcName, const char *pcDescription,
                                                   uint32_t *pVariable, CellConsoleVariableValidate validate, void *pvPrivateData);
unsigned int cellConsoleVariableAddValidatedInt64(unsigned int uiGroup, const char *pcName, const char *pcDescription,
                                                  int64_t *pVariable, CellConsoleVariableValidate validate, void *pvPrivateData);
unsigned int cellConsoleVariableAddValidatedUInt64(unsigned int uiGroup, const char *pcName, const char *pcDescription,
                                                   uint64_t *pVariable, CellConsoleVariableValidate validate, void *pvPrivateData);
unsigned int cellConsoleVariableAddValidatedFloat(unsigned int uiGroup, const char *pcName, const char *pcDescription,
                                                  float *pVariable, CellConsoleVariableValidate validate, void *pvPrivateData);
unsigned int cellConsoleVariableAddValidatedDouble(unsigned int uiGroup, const char *pcName, const char *pcDescription,
                                                   double *pVariable, CellConsoleVariableValidate validate, void *pvPrivateData);
unsigned int cellConsoleVariableAddValidatedBool(unsigned int uiGroup, const char *pcName, const char *pcDescription,
                                                 CellConsoleBoolean *pVariable, CellConsoleVariableValidate validate,
                                                 void *pvPrivateData);
unsigned int cellConsoleVariableAddValidatedString(unsigned int uiGroup, const char *pcName, const char *pcDescription,
                                                   char *pcVariable, unsigned int uiCapacity,
                                                   CellConsoleVariableValidate validate, void *pvPrivateData);

/* Stop tracking the variable stored at pvVariable. */
unsigned int cellConsoleVariableRemove(void *pvVariable);

#ifdef __cplusplus
}
#endif

#endif /* CELL_CONSOLE_PLUGINS_VARIABLE_TRACKER_H */
