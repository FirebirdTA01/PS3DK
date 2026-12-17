/* edge/libedgeanimtool/libedgeanimtool_filewriter.h - writes files with offsets between their parts,
   and data of the program for skeletons and animations.  */
#ifndef PS3DK_LIBEDGEANIMTOOL_FILEWRITER_H
#define PS3DK_LIBEDGEANIMTOOL_FILEWRITER_H

#include <iostream>
#include <list>
#include <map>
#include <string>
#include <vector>
#include <edge/libedgeanimtool/libedgeanimtool_common.h>

namespace Edge {
namespace Tools {

class BitStream;

class FileWriter {
public:
    FileWriter(const std::string &filename, bool bigEndian);
    /* The stream stays open.  Positions count from its beginning.  */
    FileWriter(std::ostream *pStream, bool bigEndian);
    ~FileWriter();
    void Close();

    /* Numbers, or Float4.  */
    template <typename T> inline void Write(T val)
    {
        const T ordered = Reverse(val, m_bigEndian);
        WriteBytes(&ordered, sizeof ordered);
    }
    void Align(unsigned int alignment);
    long GetPos();                              /* -1: error */

    /* A name for this place, after zeros for the alignment.  */
    void Label(const std::string &label, unsigned int alignment = 1);
    long GetLabelOffset(const std::string &label);      /* -1: there is none */

    /* Room for the distance to LABEL, which can come later, from LABELRELATIVETO or, if
       that is empty, from here.  PatchOffsets fills it: 0 if a label is missing.  */
    void WriteOffset16(const std::string &label, const std::string &labelRelativeTo = std::string(""));
    void WriteOffset32(const std::string &label, const std::string &labelRelativeTo = std::string(""));
    void PatchOffsets();

    /* A name that no other label has.  */
    static std::string GetUUID();

private:
    FileWriter(const FileWriter &);
    FileWriter &operator=(const FileWriter &);

    struct OffsetDef {
        enum Type { kOfs16, kOfs32 } m_type;
        std::string m_label;
        std::string m_labelRelativeTo;
        long        m_posOffset;
    };
    void WriteBytes(const void *data, size_t size);
    void AddOffset(OffsetDef::Type type, const std::string &label, const std::string &labelRelativeTo);

    std::ostream               *m_pStream;
    std::list<OffsetDef>        m_offsets;
    std::map<std::string, long> m_labels;
    bool                        m_bigEndian;
    bool                        m_streamOwner;
};

void WriteBitStreamToFile(BitStream &bitStream, FileWriter &fileWriter);

/* Several parts of data of the program in one file: edgeAnimCustomDataChunk finds each
   one by its number on the PS3.  */
class CustomDataTableEntry {
public:
    virtual ~CustomDataTableEntry() {}
    virtual void ExportData(FileWriter &fileWriter) const = 0;
    virtual unsigned int GetDataAlignment() const = 0;
    virtual unsigned int GetHashValue() const = 0;
};

class CustomDataTable : public CustomDataTableEntry {
public:
    std::vector<CustomDataTableEntry *> m_CustomDataEntries;    /* stay with the program */

    virtual void ExportData(FileWriter &fileWriter) const;
    virtual unsigned int GetDataAlignment() const { return 16; }
    virtual unsigned int GetHashValue() const;
};

/* A CustomDataCallback; customData is a CustomDataTable.  */
void ExportCustomDataTable(FileWriter &fileWriter, void *customData);

} // namespace Tools
} // namespace Edge

#endif
