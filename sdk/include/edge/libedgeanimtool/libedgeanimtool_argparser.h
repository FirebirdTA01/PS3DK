/* edge/libedgeanimtool/libedgeanimtool_argparser.h - arguments of a command line: -name value value.  */
#ifndef PS3DK_LIBEDGEANIMTOOL_ARGPARSER_H
#define PS3DK_LIBEDGEANIMTOOL_ARGPARSER_H

#include <map>
#include <string>
#include <vector>

namespace Edge {
namespace Tools {

class ArgParser {
public:
    ArgParser() {}
    ~ArgParser() {}

    /* Without the "-", and how many values follow it.  */
    void AddToken(std::string argName, int subArgCount);
    /* False: an argument is not known, or values are missing.  argv[0] is left out.  */
    bool ParseArguments(int argc, char *argv[]);
    bool ArgumentExists(std::string argName);
    std::string GetSubArgument(std::string argName, int subArgIndex);      /* empty: there is none */

private:
    std::map<std::string, int> m_tokens;
    std::map<std::string, std::vector<std::string> > m_args;
};

} // namespace Tools
} // namespace Edge

#endif
