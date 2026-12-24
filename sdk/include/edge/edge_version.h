/* The interface version of <edge/...>: 1.3.0, as EDGE_MAKE_VERSION packs it.  */
#ifndef PS3DK_EDGE_VERSION_H
#define PS3DK_EDGE_VERSION_H

#define EDGE_MAKE_VERSION(major, minor, dot, build) \
    ((major) << 20 | (minor) << 16 | (dot) << 12 | (build))

#define __EDGE_SDK_MAJOR 1
#define __EDGE_SDK_MINOR 3
#define __EDGE_SDK_DOT   0
#define __EDGE_SDK_BUILD 0
#define EDGE_SDK_VERSION EDGE_MAKE_VERSION(__EDGE_SDK_MAJOR, __EDGE_SDK_MINOR, \
                                           __EDGE_SDK_DOT, __EDGE_SDK_BUILD)

#endif
