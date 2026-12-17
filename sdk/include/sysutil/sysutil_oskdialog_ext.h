/*
 * PS3 Custom Toolchain - sysutil/sysutil_oskdialog_ext.h
 *
 * sysutil-tree alias for cell/sysutil_oskdialog_ext.h.  Samples that include
 * <sysutil/sysutil_oskdialog_ext.h> with -I .../include/sysutil resolve to the real
 * cellSysutil surface via this forwarder.
 */
#ifndef _PS3DK_SYSUTIL_OSKDIALOG_EXT_H_
#define _PS3DK_SYSUTIL_OSKDIALOG_EXT_H_
#include <cell/sysutil_oskdialog_ext.h>
#include <sysutil/sysutil_oskdialog.h>
#endif
