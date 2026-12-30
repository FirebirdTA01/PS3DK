# mstream.cmake - which libmstream a sample links; for samples with both initializers.
#
#   MSTREAM_SPURS     ON: the mixer is a task on the sample's own SPURS instance; OFF: an SPU thread
#   MSTREAM_ARCHIVE   another archive, by name or path; empty: the one that fits MSTREAM_SPURS
#
# Sets MSTREAM_LIBRARY for target_link_libraries.  The choice is a normal variable and not a cache
# entry, so it follows MSTREAM_SPURS when that changes in a build folder that exists.
option(MSTREAM_SPURS "run the mixer as a task on a SPURS instance" OFF)
set(MSTREAM_ARCHIVE "" CACHE STRING "libmstream archive, name or path; empty: the one that fits MSTREAM_SPURS")

if(MSTREAM_SPURS)
    set(MSTREAM_LIBRARY mstreamSPURSAT3)
    set(_mstream_other mstreamThreadAT3)
else()
    set(MSTREAM_LIBRARY mstreamThreadAT3)
    set(_mstream_other mstreamSPURSAT3)
endif()
if(MSTREAM_ARCHIVE STREQUAL _mstream_other)
    # Build folders made before this file existed have the name of that time in their cache.
    message(STATUS "MSTREAM_ARCHIVE is ${MSTREAM_ARCHIVE}, which does not fit MSTREAM_SPURS=${MSTREAM_SPURS}: linking ${MSTREAM_LIBRARY}")
elseif(NOT MSTREAM_ARCHIVE STREQUAL "")
    set(MSTREAM_LIBRARY "${MSTREAM_ARCHIVE}")
endif()
