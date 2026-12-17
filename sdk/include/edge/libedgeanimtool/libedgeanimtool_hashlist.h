/* edge/libedgeanimtool/libedgeanimtool_hashlist.h - names as numbers.  The library keeps all names
   that it has seen.  Not for several threads at once.  */
#ifndef PS3DK_LIBEDGEANIMTOOL_HASHLIST_H
#define PS3DK_LIBEDGEANIMTOOL_HASHLIST_H

#include <string>
#include <vector>
#include <edge/anim/edgeanim_structs.h>
#include <edge/anim/edgeanim_common.h>

namespace Edge {
namespace Tools {

struct HashListEntry {
    unsigned int m_hashValue;
    std::string  m_hashString;

    HashListEntry() : m_hashValue(0) {}
    HashListEntry(unsigned int hashValue, const char *hashString) : m_hashValue(hashValue), m_hashString(hashString) {}
    HashListEntry(unsigned int hashValue, const std::string &hashString) : m_hashValue(hashValue), m_hashString(hashString) {}
};

struct HashList {
    std::vector<HashListEntry> m_HashListEntries;
};

unsigned int GenerateNameHash(const char *hashName);
unsigned int GenerateNameHash(const std::string &hashName);
const HashList &GetNameHashList();

/* Shall two names with the same number be an error?  At first they are not.  */
void SetNameHashClashError(bool errorOnHashClash);

/* Returns the function before.  NULL: edgeAnimGenerateNameHash, as the program on the
   PS3 has it.  Another function starts a new list.  */
EdgeAnimNameHashFunc SetNameHashFunc(EdgeAnimNameHashFunc hashFunc = NULL);

} // namespace Tools
} // namespace Edge

#endif
