// cxx-ostringstream: a runtime regression for narrow-stream insertion.
//
// Guards the ILP32 path where a by-value ostreambuf_iterator could lose its
// high word across nested calls (it once made old bisect samples fail); today
// nothing checks at-runtime that a narrow ostream inserted the full value.
// Witness on both ABIs:
//   (a) int values 0, 1, -1, 16777216, INT_MAX, INT_MIN each match snprintf %d;
//   (b) long long LLONG_MAX / LLONG_MIN match snprintf %lld;
//   (c) unsigned 4294967295u matches snprintf %u;
//   (d) inserting a + int + b + negative int yields the expected text "a42b-7";
//   (e) inserting the literal "hello" yields exactly that;
//   (f) an 8-deep recursion: the bottom streams 16777216, and each level keeps
//       an unsigned local with nonzero high bits (depending on depth), folded
//       into a checksum; a high-word truncation in any level changes the sum;
//   (g) a single ostringstream reused 100 times (reset + insert 123 + read)
//       yields 123 each time.
//
// Witness output goes to stdout with printf; the harness matches on the final
// "CXX_OSTRINGSTREAM_OK / _FAIL" line and the per-case "OSS_CASE" lines.
#include <sstream>
#include <string>
#include <cstdio>
#include <climits>
#include <cstdint>

namespace {

int g_pass = 0;
int g_fail = 0;

void check(const char *name, const std::string &got, const std::string &want)
{
    if (got == want) {
        printf("OSS_CASE %s ok\n", name);
        g_pass++;
    } else {
        printf("OSS_CASE %s FAIL got=%s want=%s\n", name, got.c_str(), want.c_str());
        g_fail++;
    }
}

// Each level's local carries nonzero high 32 bits that depend on its depth,
// so a truncation in any level changes the checksum.  Depth 0 streams v;
// deeper levels return their local folded into the deeper level's.
unsigned long long insert_deep(std::ostream &os, int depth, int v)
{
    unsigned long long local = (0x5A5Aull << 48) |
                               (static_cast<unsigned long long>(depth + 1) << 32) |
                               static_cast<unsigned long long>(static_cast<unsigned>(v));
    if (depth > 0)
        return insert_deep(os, depth - 1, v) + local;
    os << v;
    return local;
}

} // namespace

int main()
{
    // (a) int values.
    {
        const int values[] = {0, 1, -1, 16777216, INT_MAX, INT_MIN};
        const char *names[] = {"a0", "a1", "am1", "a16m", "amax", "amin"};
        for (size_t i = 0; i < sizeof values / sizeof values[0]; ++i) {
            std::ostringstream oss; oss << values[i];
            char want[64]; snprintf(want, sizeof want, "%d", values[i]);
            check(names[i], oss.str(), want);
        }
    }
    // (b) long long.
    {
        std::ostringstream oss; oss << LLONG_MAX;
        char want[64]; snprintf(want, sizeof want, "%lld", LLONG_MAX);
        check("b_llmax", oss.str(), want);
        oss.str(std::string()); oss << LLONG_MIN;
        snprintf(want, sizeof want, "%lld", LLONG_MIN);
        check("b_llmin", oss.str(), want);
    }
    // (c) unsigned.
    {
        const unsigned u = 4294967295u;
        std::ostringstream oss; oss << u;
        char want[64]; snprintf(want, sizeof want, "%u", u);
        check("c_4gu", oss.str(), want);
    }
    // (d) mixed: a + 42 + b + -7.
    {
        std::ostringstream oss; oss << "a" << 42 << "b" << -7;
        check("d_mixed", oss.str(), "a42b-7");
    }
    // (e) string only.
    {
        std::ostringstream oss; oss << "hello";
        check("e_string", oss.str(), "hello");
    }
    // (f) nested 8-level recursion; stream must hold "16777216" and every
    // level's local must be intact (checksum compared main-side).
    {
        std::ostringstream oss;
        const int depth = 8, v = 16777216;
        const unsigned long long sum = insert_deep(oss, depth, v);
        char want[64]; snprintf(want, sizeof want, "%d", v);
        check("f_nested", oss.str(), want);
        // depth 8 recurses to 0: eight returns plus the base each add their
        // intact local, so nine whole values.  A high-word truncation in any
        // level changes the sum.
        unsigned long long want_sum = 0;
        for (int d = 0; d <= depth; ++d)
            want_sum += (0x5A5Aull << 48) |
                        (static_cast<unsigned long long>(d + 1) << 32) |
                        static_cast<unsigned long long>(v);
        if (sum == want_sum) {
            printf("OSS_CASE f_checksum ok\n");
            g_pass++;
        } else {
            printf("OSS_CASE f_checksum FAIL got=%llu want=%llu\n", sum, want_sum);
            g_fail++;
        }
    }
    // (g) reuse: one ostringstream, reset to empty, insert 123, read it back;
    // every one of 100 rounds must give the text "123".
    {
        std::ostringstream oss;
        std::string last;
        for (int i = 0; i < 100; ++i) {
            oss.str(std::string());
            oss << 123;
            last = oss.str();
            if (last != "123") break;
        }
        check("g_reuse", last, "123");
    }

    if (g_fail == 0)
        printf("CXX_OSTRINGSTREAM_OK pass=%d fail=0\n", g_pass);
    else
        printf("CXX_OSTRINGSTREAM_FAIL pass=%d fail=%d\n", g_pass, g_fail);
    fflush(stdout);
    return g_fail ? 1 : 0;
}
