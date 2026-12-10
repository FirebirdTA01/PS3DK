/* <cell/console/plugins/performance_data.h> - performance tables a host reads
 * through the control console.  Part of libcontrol_console_ppu.
 *
 * A data set is a named row of columns of one type (unsigned 32-bit, unsigned
 * 64-bit or double), optionally sorted into groups.  The application sets the
 * values as it measures them and calls cellConsolePerfDataIncrementDataCounter
 * once per sample (normally once per frame) to publish them; hosts read the
 * published values with the "perf_data" command.
 *
 * The functions return CELL_CONSOLE_OK or an error code from
 * <cell/control_console.h>; cellConsolePerfDataSetColumns and
 * cellConsolePerfDataSetColumnList return the new data set's handle. */
#ifndef CELL_CONSOLE_PLUGINS_PERFORMANCE_DATA_H
#define CELL_CONSOLE_PLUGINS_PERFORMANCE_DATA_H

#include <cell/control_console.h>

#ifdef __cplusplus
extern "C" {
#endif

typedef enum CellConsolePerfDataType {
	CELL_CONSOLE_PERF_TYPE_DOUBLE = 0,
	CELL_CONSOLE_PERF_TYPE_UINT32 = 1,
	CELL_CONSOLE_PERF_TYPE_UINT64 = 2
} CellConsolePerfDataType;

/* Create a data set: uiColumnCount column names follow as const char *
 * arguments (or come from the ppcNames array).  Returns a handle, or an error
 * code. */
unsigned int cellConsolePerfDataSetColumns(const char *pcDataSetName, CellConsolePerfDataType type,
                                           unsigned int uiColumnCount, ...);
unsigned int cellConsolePerfDataSetColumnList(const char *pcDataSetName, CellConsolePerfDataType type,
                                              unsigned int uiColumnCount, const char **ppcNames);

/* Name the groups (uiGroupCount const char * arguments, or an array), then give
 * each column its group index (one unsigned int argument per column, or an
 * array). */
unsigned int cellConsolePerfDataSetGroups(unsigned int uiDataSet, unsigned int uiGroupCount, ...);
unsigned int cellConsolePerfDataSetGroupList(unsigned int uiDataSet, unsigned int uiGroupCount, const char **ppcNames);
unsigned int cellConsolePerfDataSetGroupMap(unsigned int uiDataSet, ...);
unsigned int cellConsolePerfDataSetGroupMapList(unsigned int uiDataSet, unsigned int *puiGroupMap);

/* Set values: one argument per column (unsigned int for UINT32, uint64_t for
 * UINT64, double for DOUBLE), an array of the column type, or one column by
 * index or name. */
unsigned int cellConsolePerfDataSetValues(unsigned int uiDataSet, ...);
unsigned int cellConsolePerfDataSetValueList(unsigned int uiDataSet, void *pvValues);
unsigned int cellConsolePerfDataSetValueByName(unsigned int uiDataSet, const char *pcName, ...);
unsigned int cellConsolePerfDataSetValueByIndex(unsigned int uiDataSet, unsigned int uiIndex, ...);

/* Publish the values set so far as the data set's current sample. */
unsigned int cellConsolePerfDataIncrementDataCounter(unsigned int uiDataSet);

unsigned int cellConsolePerfDataFree(unsigned int uiDataSet);

#ifdef __cplusplus
}
#endif

#endif /* CELL_CONSOLE_PLUGINS_PERFORMANCE_DATA_H */
