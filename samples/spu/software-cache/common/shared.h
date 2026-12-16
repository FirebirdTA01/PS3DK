// Data that the PPU and the SPU both use.  It has the same layout on both
// sides: 32-bit fields, Pointer members (8 bytes) and one virtual table.
#ifndef SOFTWARE_CACHE_SHARED_H
#define SOFTWARE_CACHE_SHARED_H

#include <stdint.h>
#include <cell/swcache.h>

// A list that links with swcache::Pointer.
struct Node {
    int32_t value;
    int32_t visits;
    cell::swcache::Pointer<Node> next;
};

// A list that links with an ordinary 32-bit pointer.
struct PlainNode {
    int32_t value;
    int32_t visits;
#ifdef __SPU__
    PlainNode *next;
#else
    uint32_t next;
#endif
    int32_t pad;
};

// Lists with links in both directions; the SPU turns them round.
struct Link {
    int32_t value;
    cell::swcache::Pointer<Link> prev, next;
};
struct PlainLink {
    int32_t value;
#ifdef __SPU__
    PlainLink *prev, *next;
#else
    uint32_t prev, next;
#endif
};

// An object that starts in the middle of a 16-byte line and has an odd size.
struct Odd {
    uint8_t before[5];
    uint8_t body[37];
    uint8_t after[6];
};
struct OddBody {
    uint8_t byte[37];
};

struct Block {
    uint32_t word[32];
};

// The PPU makes objects of these classes; the SPU calls their functions.
class Shape {
public:
    Shape(int n) : calls(0), number(n) {}
    virtual int area();
    virtual int unusedOnSpu() { return -1; }
    virtual int corners();
    int32_t calls;
    int32_t number;
};
class Square : public Shape {
public:
    Square(int n, int s) : Shape(n), side(s) {}
    virtual int area();
    int32_t side;
};
class Box : public Shape {
public:
    Box(int n, int w, int h) : Shape(n), width(w), height(h) { fill[0] = fill[9] = 7; }
    virtual int area();
    virtual int corners();
    int32_t fill[10];
    int32_t width;
    int32_t height;
};

enum { ID_SHAPE, ID_SQUARE, ID_BOX, ID_COUNT };

class ShapeTable : public cell::swcache::ClassIdTabHeader {
public:
#ifndef __SPU__
    void add(char *table, uint16_t id) { insertVtab(table, id); }
#endif
protected:
    Vtab2id mContents[ID_COUNT];
};

enum {
    NODES = 60,
    PLAIN_NODES = 40,
    LINKS = 50,
    BLOCKS = 300,
    LARGE_WORDS = 5000,         // more than one DMA transfer can carry
    SHAPES = 3
};

struct Result {
    uint32_t checks;
    uint32_t failures;
    uint32_t firstLine;
    uint32_t done;
} __attribute__((aligned(16)));

struct Job {
    uint32_t nodes;
    uint32_t plainNodes;
    uint32_t odd;
    uint32_t blocks;
    uint32_t large;
    uint32_t shapes[SHAPES];
    uint32_t shapeTable;
    uint32_t shapeTableSize;
    uint32_t variable;
    uint32_t readOnly;
    uint32_t result;
    uint32_t links;
    uint32_t plainLinks;
    uint32_t pad;
} __attribute__((aligned(128)));

#endif
