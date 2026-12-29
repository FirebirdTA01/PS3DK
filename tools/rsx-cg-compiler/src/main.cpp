/*
 * rsx-cg-compiler — Cg → RSX (NV40) compiler driver.
 *
 * Parses through preprocessor + lexer + parser, runs semantic analysis,
 * builds the hardware-agnostic IRModule, then lowers + emits NV40 ucode.
 */

#include <cerrno>
#include <cstdint>
#include <cstdio>
#include <cstring>
#include <algorithm>
#include <cstdlib>
#include <fstream>
#include <iostream>
#include <sstream>
#include <optional>
#include <string>
#include <vector>

#include "ast.h"
#include "parser.h"
#include "preprocessor.h"
#include "semantic.h"
#include "nested_arrays.h"
#include "struct_returns.h"
#include "ir.h"
#include "ir_builder.h"
#include "ir_passes.h"
#include "implicit_texcoord.h"
#include "implicit_attribute.h"
#include "implicit_output.h"
#include "constant_canon.h"
#include "matrix_select.h"
#include "branch_stamp.h"
#include "builtin_shader_header_api.h"
#include "nv40/nv40_emit.h"
#include "nv40/nvfx_shader.h"
#include "nv40/nv40_discard_guards.h"
#include "nv40/nv40_if_convert.h"
#include "compile_options.h"
#include "extensions.h"
#include "cg_container_fp.h"
#include "cg_container_vp.h"
#include "version.h"

extern "C" {
#include "ffp_emit.h"
}

namespace
{

// Minimal driver context.  We deliberately do NOT pull in the Vita compiler's
// CompilerContext because compiler_options.h transitively drags the
// USSE back-end types (UsseProgram lives in lowering.h).
struct CompilerContext
{
    std::string              inputFile;
    std::string              entryName = "main";
    std::vector<std::string> includeDirs;
    std::string              containerOutPath;  // --emit-container <path>
    std::string              cgbContainerOutPath;  // --emit-cgb-container <path>
    bool                     noStdLib = false;

    // -DNAME / -DNAME=VALUE, in the order given.  A name given twice keeps
    // the LAST value (the C compilers' rule); the first occurrence is reported
    // on stderr so a build script that meant to override does not do so
    // silently.  Empty (the pair) means the name is defined with an empty body.
    std::vector<std::pair<std::string, std::string>> defines;

    enum class Profile { Unknown, FragmentRsx, VertexRsx };
    Profile profile = Profile::VertexRsx;

    rsx_cg::CompileOptions   compileOpts;       // --O0..O3 / --fastmath etc.

    // --extension=<name>.  Kept apart from compileOpts on purpose: that
    // struct is the flags that change output bytes, and an enabled
    // extension changes none - its enabled output is the plain source's.
    rsx_cg::ExtensionSet     extensions;

    // Populated by runPreprocessor — Cg pragma surface that the lexer
    // drops before it reaches the parser.
    std::vector<std::string> alphakillSamplers;
};

void usage()
{
    std::fprintf(stderr,
        "rsx-cg-compiler — Cg → RSX (NV40) compiler (%s)\n"
        "\n"
        "Usage: rsx-cg-compiler [options] <shader.cg>\n"
        "\n"
        "Options:\n"
        "  -p, --profile <name>   sce_fp_rsx | sce_vp_rsx (default: sce_vp_rsx)\n"
        "  -e, --entry <name>     Entry function (default: main)\n"
        "  -I <dir>               Add include directory\n"
        "  -DNAME / -DNAME=VALUE Define a macro before preprocessing\n"
        "                         (the last value of a repeated name wins)\n"
        "  --no-stdlib            Skip the embedded Cg standard-library header\n"
        "  --emit-container <p>   Write the .vpo/.fpo container to <p> (binary)\n"
        "  --emit-cgb-container <p> Write the compact CGB\\0 container to <p> (binary)\n"
        "  --general-lowering     Accepted and ignored: the general path is\n"
        "                         the default (removed after one release)\n"
        "  --dump-ast             Print the parsed AST to stdout\n"
        "  --stats                Print program statistics to stderr (instructions,\n"
        "                         inline constant blocks, uniform patch slots, registers)\n"
        "  --dump-ir              Print the generated IR module to stdout\n"
        "  --dump-preprocess     Emit the preprocessed (macro-expanded) text\n"
        "                         to stdout and stop (like C -E); tests use\n"
        "                         this to observe __DATE__/__TIME__/__LINE__/\n"
        "                         __FILE__ expansions without the full pipeline\n"
        "  --extension=<name>     Enable a named extension to the established\n"
        "                         compiler's language (repeatable; none by\n"
        "                         default, so an unflagged compile accepts and\n"
        "                         emits what the established compiler does)\n"
        "  --list-extensions      List the supported extension names and exit\n"
        "  --psgl-ffp-library <state.txt> -o <shaders.bin>\n"
        "                         Build a PSGL fixed-function shader library\n"
        "                         (must be the first argument)\n"
        "  -h, --help             Show this message\n"
        "  -V, --version          Print version and exit\n",
        RSX_CG_COMPILER_VERSION);
    std::fprintf(stderr,
        "\n"
        "Optimization (fragment profile only; VP output is insensitive):\n"
        "  -O0                    Pack fragment scalars only where a program is\n"
        "                         estimated to need more than 48 registers, and\n"
        "                         leave out five optional fragment steps: new\n"
        "                         registers over the finished program, the order\n"
        "                         with fewer values held, the build without\n"
        "                         copies, removal of loads of 0, merging of\n"
        "                         equal texture reads\n"
        "  -O1 / -O2 / -O3        Optimization level (default: -O1); all three\n"
        "                         give the same output: fragment scalars are\n"
        "                         packed into shared registers where that gives\n"
        "                         a program fewer registers\n"
        "  -O4                    Reserved for searches that cost compile time;\n"
        "                         gives the default program today\n"
        "  --simplify-all         Remove every operation of a fragment program\n"
        "                         that does nothing; the program gets shorter and\n"
        "                         its order changes.  Often faster with mipmapped\n"
        "                         or compressed textures, can be slower with large\n"
        "                         plain ones: measure it (default: off)\n"
        "  --fastmath             Enable fast-math optimizations (default)\n"
        "  --nofastmath           Accepted for compatibility; no effect yet\n");
}

// A macro name is a C identifier: a letter or underscore, then letters,
// digits or underscores.  The lexer's own rule (lexer.cpp scanIdentifierOrKeyword),
// so a name the preprocessor would not accept as a #define target is refused
// here, before any file is read, with the same vocabulary the C compilers use.
static bool isValidMacroName(const std::string& name)
{
    if (name.empty())
        return false;
    unsigned char first = static_cast<unsigned char>(name[0]);
    if (!std::isalpha(first) && first != '_')
        return false;
    for (std::size_t n = 1; n < name.size(); ++n)
    {
        unsigned char c = static_cast<unsigned char>(name[n]);
        if (!std::isalnum(c) && c != '_')
            return false;
    }
    return true;
}

// One -D specification, already validated for its name: "NAME" defines the
// name to 1, "NAME=VALUE" defines it to VALUE (VALUE may be empty), and a
// name given twice keeps the LAST value with a note on stderr, the way the C
// compilers resolve a repeated -D.  An empty spec ("-D" with nothing after it)
// is refused.
static void addDefine(CompilerContext& ctx, const std::string& spec)
{
    if (spec.empty())
    {
        std::fprintf(stderr, "rsx-cg-compiler: -D needs a name; write -DNAME or -DNAME=VALUE\n");
        std::exit(1);
    }
    const std::size_t eq = spec.find('=');
    const std::string name = eq == std::string::npos ? spec : spec.substr(0, eq);
    const std::string value = eq == std::string::npos ? std::string("1") : spec.substr(eq + 1);
    if (!isValidMacroName(name))
    {
        std::fprintf(stderr,
            "rsx-cg-compiler: invalid macro name '%s' in -D; a name is a letter or underscore followed by letters, digits or underscores\n",
            name.c_str());
        std::exit(1);
    }
    for (auto& existing : ctx.defines)
    {
        if (existing.first == name)
        {
            std::fprintf(stderr,
                "rsx-cg-compiler: note: -D%s given more than once; the last value wins\n",
                name.c_str());
            existing.second = value;
            return;
        }
    }
    ctx.defines.emplace_back(name, value);
}

// One greppable refusal shape.  Diagnostic lines that travel as plain
// strings through the back end are prefixed `rsx-cg-compiler: error: ` only
// when the compile is being refused and the line is not already shaped as an
// error or a warning; a line that compiles never gains the prefix.
static void printRefusalLine(const std::string& line, bool refused)
{
    if (refused &&
        line.find("error:") == std::string::npos &&
        line.find("warning:") == std::string::npos)
    {
        std::fprintf(stderr, "rsx-cg-compiler: error: %s\n", line.c_str());
        return;
    }
    std::fprintf(stderr, "%s\n", line.c_str());
}

std::string slurpFile(const std::string& path)
{
    // ios::binary: this file may be UTF-16 and the source-text hook
    // (admitSourceText) must see the NUL bytes it uses to tell a UTF-16
    // file apart from a C file.  Text mode would translate NUL/LF and
    // corrupt that distinction on a Windows host.
    std::ifstream in(path, std::ios::binary);
    if (!in)
    {
        std::fprintf(stderr, "rsx-cg-compiler: cannot open %s\n", path.c_str());
        std::exit(1);
    }
    std::stringstream buf;
    buf << in.rdbuf();
    return buf.str();
}

std::string runPreprocessor(const std::string& sourceCode,
                            CompilerContext& ctx)
{
    std::ostringstream composed;

    if (!ctx.noStdLib)
    {
        const std::string virtName = GetBuiltinShaderHeaderName();
        const std::string virtText = GetBuiltinShaderHeaderSource();
        composed << "#line 1 \"" << virtName << "\"\n" << virtText << "\n";
    }

    composed << "#line 1 \"" << ctx.inputFile << "\"\n" << sourceCode;

    Preprocessor pp;
    for (const auto& dir : ctx.includeDirs)
    {
        pp.addIncludePath(dir);
    }
    // -DNAME / -DNAME=VALUE, before the source is preprocessed.  The name
    // was validated at the option-parsing site; defineMacro tokenises the
    // value eagerly, so a value that does not tokenise (for example -DUNUSED=@)
    // is reported at definition time and stops with exit 1 even when the macro
    // is never used — unlike a #define body that does not tokenise, which the
    // preprocessor only reports when the macro is expanded.
    for (const auto& def : ctx.defines)
    {
        pp.defineMacro(def.first, def.second);
    }
    // The same admission rule the main source went through, on every
    // #include's raw bytes.  Not installing this is the failure where the
    // extension does not reach includes: their BOM gets the lexer's generic
    // error with no hint, and with the flag on it is not stripped.  The
    // include rows of extension-bom-test.sh exist to catch exactly that.
    pp.setSourceTextHook([&ctx](std::string& text, const std::string& path)
    {
        rsx_cg::admitSourceText(text, path, ctx.extensions);
    });
    std::string out = pp.process(composed.str(), ctx.inputFile);
    ctx.alphakillSamplers = pp.alphakillSamplers();
    ctx.compileOpts.keepUnreadFetches = !ctx.alphakillSamplers.empty();
    return out;
}

struct DriverFlags
{
    bool dumpAst = false;
    bool dumpIr = false;
    bool stats = false;   // --stats: one line of program statistics on stderr
    bool dumpPreprocess = false;
    bool quiet = false;   // no Entry point / Stage / IR functions lines
};

// --stats: what the emitted program costs, on stderr so container and dump output stay byte-identical.
// Fragment: 16-byte instruction slots, the inline constant blocks that follow an instruction reading a
// constant (literals and uniforms; there are no FP constant registers), the uniform slots the runtime patches
// each time a parameter is set, and the register count. Vertex: 16-byte instructions (constants live in
// registers).
static void printProgramStats(bool fragment, const std::vector<uint32_t>& words, const nv40::FpAttributes& fp)
{
    if (!fragment)
    {
        std::fprintf(stderr, "rsx-cg-compiler stats: vp instructions=%zu ucode_bytes=%zu\n",
                     words.size() / 4, words.size() * 4);
        return;
    }
    size_t insns = 0, constBlocks = 0, kills = 0;
    for (size_t i = 0; i + 3 < words.size();)
    {
        ++insns;
        {
            const uint32_t op = (words[i] >> 16) | (words[i] << 16);   // on-disk halfword swap
            const uint32_t src1 = (words[i + 2] >> 16) | (words[i + 2] << 16);
            if (!(src1 & NV40_FP_OP_OPCODE_IS_BRANCH) &&   // the flow-control flag lives in SRC1, bit 31
                ((op & NVFX_FP_OP_OPCODE_MASK) >> NVFX_FP_OP_OPCODE_SHIFT) == NVFX_FP_OP_OPCODE_KIL)
                ++kills;   // counted from the ucode: the container field is 8 bits wide
        }
        bool readsConst = false;
        for (int pos = 1; pos <= 3; ++pos)
        {
            const uint32_t w = (words[i + pos] >> 16) | (words[i + pos] << 16);   // on-disk halfword swap
            if (((w & NVFX_FP_REG_TYPE_MASK) >> NVFX_FP_REG_TYPE_SHIFT) == NVFX_FP_REG_TYPE_CONST) readsConst = true;
        }
        i += 4;
        if (readsConst && i + 3 < words.size()) { ++constBlocks; i += 4; }
    }
    size_t patched = 0;
    for (const auto& u : fp.embeddedUniforms) patched += u.ucodeByteOffsets.size();
    std::fprintf(stderr, "rsx-cg-compiler stats: fp instructions=%zu inline_const_blocks=%zu "
                 "uniform_patch_slots=%zu uniforms_embedded=%zu registers=%u kil=%zu ucode_bytes=%zu\n",
                 insns, constBlocks, patched, fp.embeddedUniforms.size(), unsigned(fp.registerCount),
                 kills, words.size() * 4);
}

// The whole compile, from source text to a container (or the ucode dump).
// main() drives it for one file; --psgl-ffp-library calls it once per
// generated program with containerOut set, so the bytes stay in memory.
int compileProgram(CompilerContext& ctx, const std::string& source,
                   const DriverFlags& flags, std::vector<uint8_t>* containerOut)
{
    std::string sourceCode = source;
    std::string preprocessed;
    try
    {
        // Admission runs on the main file's own bytes, before the stdlib
        // and #line text are composed in front of them, and inside this
        // try so a refusal is the same exit-1-no-artifact as any other
        // preprocessor error.  slurpFile reads in ios::binary (no NUL/LF
        // translation) so the UTF-16 marks and NUL code units reach the
        // detector exactly as stored.
        rsx_cg::admitSourceText(sourceCode, ctx.inputFile, ctx.extensions);
        preprocessed = runPreprocessor(sourceCode, ctx);
    }
    catch (const std::exception& err)
    {
        std::fprintf(stderr, "%s\n", err.what());
        return 1;
    }

    if (flags.dumpPreprocess)
    {
        std::cout << preprocessed;
        if (preprocessed.empty() || preprocessed.back() != '\n')
            std::cout << '\n';
        return 0;
    }

    std::vector<ParseError> parseErrors;
    ParserConfig parserConfig;
    parserConfig.standardDeclaratorTypes =
        ctx.extensions.has(rsx_cg::Extension::DeclaratorTypes);
    parserConfig.helperStaticParameters =
        ctx.extensions.has(rsx_cg::Extension::StaticParameters);
    parserConfig.staticParameterEnableFlag =
        rsx_cg::enableFlag(rsx_cg::Extension::StaticParameters);
    parserConfig.entryPointName = ctx.entryName;
    parserConfig.glslTypes = ctx.extensions.has(rsx_cg::Extension::GlslTypes);
    parserConfig.glslTypeEnableFlag = rsx_cg::enableFlag(rsx_cg::Extension::GlslTypes);
    auto ast = parseShaderSource(preprocessed, ctx.inputFile, &parseErrors, parserConfig);

    int errorCount = 0;
    for (const auto& err : parseErrors)
    {
        std::fprintf(stderr, "%s: %s: %s\n",
                     err.loc.toString().c_str(),
                     err.isWarning ? "warning" : "error",
                     err.message.c_str());
        if (!err.isWarning) ++errorCount;
    }
    if (errorCount > 0)
    {
        std::fprintf(stderr, "rsx-cg-compiler: %d parse error(s).\n", errorCount);
        return 1;
    }

    if (!ast)
    {
        std::fprintf(stderr, "rsx-cg-compiler: parse produced no AST.\n");
        return 1;
    }

    if (flags.dumpAst)
    {
        std::cout << "-- AST ----------------------------------------------------------\n";
        AstPrinter printer;
        printer.print(*ast);
        std::cout << "----------------------------------------------------------------\n";
    }

    copyReturnedStructParameters(*ast, ctx.entryName);
    SemanticAnalyzer semantic(ctx.extensions.has(rsx_cg::Extension::GlslFunctions),
                              rsx_cg::enableFlag(rsx_cg::Extension::GlslFunctions));
    const ShaderStage stage =
        (ctx.profile == CompilerContext::Profile::FragmentRsx)
            ? ShaderStage::Fragment
            : ShaderStage::Vertex;
    semantic.setShaderStage(stage);
    semantic.setEntryPoint(ctx.entryName);

    const bool semanticOk = semantic.analyze(*ast);
    for (const auto& diag : semantic.diagnostics())
    {
        std::cerr << diag.toString() << std::endl;
    }
    if (!semanticOk)
    {
        std::fprintf(stderr, "rsx-cg-compiler: semantic analysis failed (%u error(s)).\n",
                     semantic.errorCount());
        return 1;
    }
    const auto nestedErrors = flattenNestedArrays(*ast, semantic.shaderInfo().entryPoint);
    for (const auto& e : nestedErrors)
        std::cerr << e.loc.toString() << ": error: " << e.message << std::endl;
    if (!nestedErrors.empty()) return 1;

    // Fragment constant sharing (canonicalizeConstants) is tried first; when
    // the program it produces fails to emit, the IR pipeline runs again
    // without it, and only the kept attempt's emit diagnostics are printed.
    // Likewise a large fixed-count fragment loop is first kept as a hardware
    // loop (static-loop-regions); when a program that kept one fails to build
    // or to emit, it is compiled again with every such loop expanded.
    decltype(IRBuilder{}.build(*ast, semantic)) irModule;
    nv40::UcodeOutput  ucode;
    nv40::FpAttributes fpAttrs;
    nv40::VpAttributes vpAttrs;
    std::string        irDump;
    bool fpConstCanon = true;
    bool keepStaticLoops = true;
    // A fragment entry that returns from inside an if is first built as
    // written; when that fails to build or to emit, it is compiled again with
    // its returns merged into one (entry-early-returns).  When the merged
    // form fails too, the program is compiled once more as written, so the
    // diagnostics printed are those of the ordinary build.
    bool mergeEntryReturns = false;
    bool mergeEntryReturnsTried = false;
    // --simplify-all.  A fragment program without any operation that does
    // nothing is shorter, but a value can then live longer and need more
    // registers, which can cost more time than the instructions save (measured
    // on the PS3: 34 fewer instructions and 5 more registers, 8 percent slower).  It is one
    // operation that decides this, not all of them.  So a program whose
    // registers cost time is also compiled with all of them kept, and when
    // that needs fewer registers, once more for each operation with only that
    // one kept.  Taken is the form with the lowest product of instructions and
    // register time, of those the one with the fewest registers, then the
    // first.  Tests look at the plain form: RSX_FP_FORMS=1, and RSX_FP_REASSIGN
    // for the register step alone.
    constexpr size_t kMostTries = 64;
    bool simplifyAll = ctx.compileOpts.simplifyAll && stage == ShaderStage::Fragment;
    // Without the option, a program that keeps operations that do nothing is
    // built a second time as if it had been given.  That build is taken when
    // it is worth it (fragmentWorthIt) and saves more than one instruction.  Of 202 programs measured on the PS3 with six kinds of
    // texture, the rule takes 23: 9 percent faster in the mean, 22 faster
    // with every texture, one up to 10.5 percent slower with one of them; all
    // 202 taken, 33 were slower with some texture, by up to 28 percent.
    // For the tests: RSX_FP_SIMPLIFY_TRIAL=0 leaves the trial out.
    const char* simplifyTrialSetting = std::getenv("RSX_FP_SIMPLIFY_TRIAL");
    const bool simplifyTrialAllowed = !simplifyAll && stage == ShaderStage::Fragment &&
                                      ctx.compileOpts.opt != rsx_cg::OptLevel::O0 &&
                                      !(simplifyTrialSetting && simplifyTrialSetting[0] == '0');
    bool simplifyTrial = false;             // this is the second build
    bool nothingsLeft = false;              // the first one kept such operations
    const auto otherFormsTried = [&] { return simplifyAll && std::getenv("RSX_FP_FORMS") == nullptr &&
                               std::getenv("RSX_FP_REASSIGN") == nullptr; };
    bool tryOtherForms = otherFormsTried();
    struct Compiled
    {
        decltype(IRBuilder{}.build(*ast, semantic)) irModule;
        nv40::UcodeOutput  ucode;
        nv40::FpAttributes fpAttrs;
        std::string        irDump;
    };
    std::optional<Compiled> simplified;     // the best form so far
    AlgebraicSimplification::Choice choice;
    size_t found = 0;                       // operations that do nothing
    // Equal texture reads.  A source often reads one texture at one
    // coordinate several times (tex2D(t, c).r + ... then tex2D(t, c).g, or a
    // helper called with the same position).  The program is compiled as
    // before first; then once more with equal reads merged, and that form is
    // taken only when it is not longer and needs no more registers.  The
    // first result then lives until its last use, which can cost a copy or a
    // register.  Measured on the PS3 with 40 repeats in turned order: the 17
    // different programs of the test set that this rule changed were 15.6
    // percent faster in the mean and none slower, and four that kept their
    // length with one read fewer were 0 to 12 percent faster; the one program
    // that got one instruction longer for eleven reads fewer was 2.4 to 3.1
    // percent slower.  Two that needed one register more were faster too (2.5
    // to 19 percent), which is too few to make a rule from, so they stay out.
    // A trial that fails anywhere is dropped without a message, unless
    // RSX_FP_TEX_MERGE_REPORT is set: then one line says what the trial did.
    // -O0 leaves the trial out, as it does the other optional steps.  So does
    // a program with an alphakill sampler: there a read that nothing uses is
    // kept, so the second read would stay in the program and nothing be won.
    // For the
    // tests: RSX_FP_TEX_MERGE=0 leaves the trial out, 2 takes its result
    // whenever it builds.
    if (const char* blocks = std::getenv("RSX_FP_IF"))
        ctx.compileOpts.ifBlocks = std::min(std::max(std::atoi(blocks), 0), 2);
    const char* texMergeSetting = std::getenv("RSX_FP_TEX_MERGE");
    const bool texMergeAllowed = stage == ShaderStage::Fragment &&
                                 ctx.compileOpts.opt != rsx_cg::OptLevel::O0 &&
                                 !ctx.compileOpts.keepUnreadFetches &&
                                 !(texMergeSetting && texMergeSetting[0] == '0');
    bool texTrial = false;                  // this run merges equal texture reads
    size_t texWould = 0;                    // the builds before the trial: reads the trial would merge.
                                            // 0: the trial would do what they did step for step, merge
                                            // nothing and leave the plain form, so it is not run.
    size_t texMerged = 0;                   // above 0: some run of the trial merged a read.  Not a
                                            // number of reads: the passes run again at every retry.
    std::optional<Compiled> plain;          // the program as compiled without it
    std::optional<Compiled> unsimplified;   // the first build
    std::vector<std::string> notesShown;    // of the IR builder, each line once
    for (;;)
    {
    for (;;)
    {
    for (;;)
    {
        bool fpCanonChanged = false;
        bool gaveUp = false;                // only while another form is tried
        choice.number.clear();
        IRBuilder irBuilder;
        irBuilder.setKeepStaticLoops(keepStaticLoops);
        irBuilder.setMergeEntryReturns(mergeEntryReturns);
        irModule = irBuilder.build(*ast, semantic);
        // One source may be built several times here; a note of the builder
        // is shown once, where its first build gave it.
        for (const std::string& line : irBuilder.notes())
            if (std::find(notesShown.begin(), notesShown.end(), line) == notesShown.end())
            {
                std::fprintf(stderr, "%s\n", line.c_str());
                notesShown.push_back(line);
            }
        const bool loopsKept = keepStaticLoops && irBuilder.staticLoopsKept() > 0;
        if ((irBuilder.hasErrors() || !irModule) && loopsKept)
        {
            keepStaticLoops = false;
            continue;
        }
        if ((irBuilder.hasErrors() || !irModule) && mergeEntryReturns)
        {
            mergeEntryReturns = false;
            fpConstCanon = true;
            keepStaticLoops = true;
            continue;
        }
        if ((irBuilder.hasErrors() || !irModule) && (simplified || texTrial || simplifyTrial))
            break;
        if (irBuilder.hasErrors() || !irModule)
        {
            for (const auto& err : irBuilder.errors())
            {
                std::fprintf(stderr, "%s\n", err.c_str());
            }
            std::fprintf(stderr, "rsx-cg-compiler: IR generation failed.\n");
            return 1;
        }

        if (stage == ShaderStage::Fragment && ctx.compileOpts.ifBlocks != 0)
            for (auto& fn : irModule->functions)
                if (fn && fn->isEntryPoint) rsx_cg::stampBranches(*fn);

        // Generic IR cleanup: iterate AlgebraicSimplification +
        // CommonSubexprElimination + DeadCodeElimination until fixpoint.
        // Each pass can make work for another, and the simplification applies
        // one replacement per call, so a manual loop is needed.  Cap at 8
        // iterations as a sanity stop — typical entry points settle in 2-3.
        //
        // After loop unrolling, dead-store iterations leave behind orphan
        // Add / LoadAttribute chains that DCE drops.  AlgebraicSimplification
        // collapses `0 + x` (the leading constant of an `acc = 0; acc += ...`
        // pattern) and CSE deduplicates the repeated `shuffle vcol .x`
        // results — both prerequisites for the scale-fold detector to
        // recognise an unrolled scalar accumulator.
        for (int iter = 0; iter < 8; ++iter)
        {
            bool changed = false;
            for (auto& fn : irModule->functions)
            {
                if (!fn->isEntryPoint) continue;
                // Both stages.  In a fragment program the extra sharing merges
                // short-circuit RHS copies (CSE keeps the RHS tag when an eager
                // copy merges, so a short-circuit RHS shared with an ordinary use
                // is still refused; the lowering admits a value shared only by
                // RHS users).  Sharing can also lengthen live ranges past the
                // temp budget, so a fragment program that then fails to emit is
                // compiled again without it: sharing never costs acceptance.
                if ((stage == ShaderStage::Vertex || fpConstCanon) &&
                    rsx_cg::canonicalizeConstants(*fn))
                {
                    changed = true;
                    if (stage == ShaderStage::Fragment) fpCanonChanged = true;
                }
                // With shared literals, any(v) and the explicit v.x != 0 || ...
                // must read lanes the same way to merge the same comparisons.
                if (stage == ShaderStage::Fragment && fpConstCanon &&
                    rsx_cg::canonicalizeLaneReads(*fn))
                {
                    changed = true;
                    fpCanonChanged = true;
                }
                if (stage == ShaderStage::Fragment && rsx_cg::foldFixedArithmetic(*fn))
                    changed = true;
                if (rsx_cg::dropWholeCuts(*fn))
                    changed = true;
                if (rsx_cg::cutAfterSelection(*fn))
                    changed = true;
                if (rsx_cg::floorSignlessRemainders(*fn))
                    changed = true;
                if (stage == ShaderStage::Vertex && rsx_cg::readPastComponentWrites(*fn))
                    changed = true;
                AlgebraicSimplification algsimp(simplifyAll ? &choice : nullptr);
                if (algsimp.runOnFunction(*fn))     changed = true;
                CommonSubexprElimination cse(stage == ShaderStage::Fragment, texTrial,
                                             texMergeAllowed && !texTrial);
                if (cse.runOnFunction(*fn))         changed = true;
                texMerged += cse.textureReadsMerged();
                texWould += cse.textureReadsWouldMerge();
                // Alpha-kill sampling can discard a fragment even if nobody
                // consumes the sampled value. Until sampler provenance is on
                // the IR operation, preserve all fetches in such programs.
                DeadCodeElimination dce(!ctx.alphakillSamplers.empty());
                if (dce.runOnFunction(*fn))         changed = true;
            }
            if (!changed) break;
        }
        // What an operation that does nothing is, the pass itself says; with
        // `none` it only counts them.
        if (simplifyTrialAllowed && !simplifyTrial)
            for (auto& fn : irModule->functions)
                if (fn->isEntryPoint)
                {
                    AlgebraicSimplification::Choice count;
                    count.none = true;
                    AlgebraicSimplification(&count).runOnFunction(*fn);
                    nothingsLeft = nothingsLeft || !count.number.empty();
                }
        if (texTrial && texMerged == 0)
            break;                          // nothing to merge: the plain form stands

        // C6014 (t_52640169): a vertex program must write POSITION/HPOS on some
        // path.  Measured on the established compiler: refused when the program writes only
        // other outputs, or declares `out float4 o : POSITION` and never assigns
        // it; accepted for a write on one path, a partial write, or an HPOS
        // struct member.  We accepted all three refused shapes.
        if (stage == ShaderStage::Vertex)
        {
            for (const auto& fn : irModule->functions)
            {
                if (!fn->isEntryPoint) continue;
                bool positionWritten = false;
                for (const auto& block : fn->blocks)
                {
                    if (!block) continue;
                    for (const auto& inst : block->instructions)
                    {
                        if (!inst || inst->op != IROp::StoreOutput || inst->operands.empty()) continue;
                        std::string sem = inst->semanticName;
                        for (char& c : sem) c = static_cast<char>(std::toupper(static_cast<unsigned char>(c)));
                        if (sem == "POSITION" || sem == "HPOS") positionWritten = true;
                    }
                }
                if (!positionWritten)
                {
                    std::fprintf(stderr, "%s: error C6014: Required output 'HPOS' not written\n",
                                 ctx.inputFile.c_str());
                    return 1;
                }
            }
        }

        // Run NV40-specific IR transforms before back-end lowering.
        //
        // CF-2 first (general-path-discard): give every `discard` the path condition
        // that reaches it, while the control flow is still intact.  It has to
        // precede convertSimpleIfElse - that pass's shape 5 hoists a then-arm
        // discard into the entry block and deletes the CondBranch, after
        // which the guard is recoverable only by position, which is the
        // fragility this removes.
        {
            nv40::DiscardGuardResult dg = nv40::materialiseDiscardGuards(*irModule);
            if (!dg.ok && (simplified || texTrial || simplifyTrial))
                break;
            for (const auto& diag : dg.diagnostics)
                printRefusalLine(diag, !dg.ok);
            if (!dg.ok)
            {
                std::fprintf(stderr, "NV40 discard guards failed: bailing out.\n");
                return 1;
            }
        }

        // Then: collapse simple if-else diamonds into Select so the
        // existing FP emit path handles them without IF/ELSE/ENDIF.
        nv40::convertSimpleIfElse(*irModule);

        // A select between two matrices becomes per-row selects (matrix_select.h).
        for (auto& fn : irModule->functions)
            if (fn) rsx_cg::splitMatrixSelects(*fn);

        // Implicit TEXCOORDs go to the fragment inputs the program still reads
        // (t_3289f98f), decided once the if/else diamonds are selects: a select
        // on a constant condition is folded first and dead code dropped, so an
        // input read only on a constant-false path counts as unread (measured).
        if (stage == ShaderStage::Fragment)
        {
            for (auto& fn : irModule->functions)
            {
                if (!fn->isEntryPoint) continue;
                const rsx_cg::SelectFold fold = rsx_cg::foldConstantSelects(*fn, irModule->globals);
                if (fold == rsx_cg::SelectFold::Failed && (simplified || texTrial || simplifyTrial))
                {
                    gaveUp = true;
                    break;
                }
                if (fold == rsx_cg::SelectFold::Failed)
                {
                    printRefusalLine("nv40-general: constant select folding did not converge "
                                     "(a select cycle); refusing rather than binding implicit "
                                     "TEXCOORDs to inputs a dead path keeps alive", true);
                    return 1;
                }
                if (fold == rsx_cg::SelectFold::Changed)
                {
                    DeadCodeElimination dce(!ctx.alphakillSamplers.empty());
                    while (dce.runOnFunction(*fn)) {}
                }
                rsx_cg::bindImplicitTexCoords(*fn, semantic.shaderInfo().implicitTexCoordOrder,
                                              semantic.shaderInfo().explicitTexCoords);
                if (const std::string unbound = rsx_cg::bindImplicitOutputs(*fn); !unbound.empty()) {
                    if (simplified || texTrial || simplifyTrial)
                    {
                        gaveUp = true;
                        break;
                    }
                    std::fprintf(stderr, "%s: error: output '%s' has no semantic and no free %s index is left for it; "
                                 "refusing rather than dropping the write\n", ctx.inputFile.c_str(), unbound.c_str(),
                                 fn->implicitOutputFamily.c_str());
                    return 1;
                }
            }
        }

        if (gaveUp)
            break;

        // Implicit vertex attributes likewise go to the inputs the program
        // still reads, lowest ATTR no explicit semantic claims (measured).
        if (stage == ShaderStage::Vertex)
        {
            for (auto& fn : irModule->functions)
            {
                if (!fn->isEntryPoint) continue;
                const rsx_cg::SelectFold fold = rsx_cg::foldConstantSelects(*fn, irModule->globals);
                if (fold == rsx_cg::SelectFold::Failed)
                {
                    printRefusalLine("nv40-general: constant select folding did not converge "
                                     "(a select cycle); refusing rather than binding implicit "
                                     "attributes to inputs a dead path keeps alive", true);
                    return 1;
                }
                if (fold == rsx_cg::SelectFold::Changed)
                {
                    DeadCodeElimination dce(false);
                    while (dce.runOnFunction(*fn)) {}
                }
                const std::string matrixGap = rsx_cg::unsupportedVaryingMatrixInput(*fn);
                if (!matrixGap.empty())
                {
                    printRefusalLine("nv40-general: " + matrixGap +
                                     " (vp-varying-matrix-input); refusing rather than reading the wrong attributes", true);
                    return 1;
                }
                rsx_cg::bindImplicitAttributes(*fn);
                if (const std::string unbound = rsx_cg::bindImplicitOutputs(*fn); !unbound.empty()) {
                    std::fprintf(stderr, "%s: error: output '%s' has no semantic and no free %s index is left for it; "
                                 "refusing rather than dropping the write\n", ctx.inputFile.c_str(), unbound.c_str(),
                                 fn->implicitOutputFamily.c_str());
                    return 1;
                }
            }
        }

        if (flags.dumpIr)
            irDump = irModule->toString();

        if (stage == ShaderStage::Fragment)
        {
            nv40::FpEmitResult r = nv40::emitFragmentProgramEx(
                *irModule, ctx.entryName, ctx.compileOpts);
            ucode   = std::move(r.ucode);
            fpAttrs = r.attrs;
            const auto better = [&] {
                const auto time = [](const nv40::FpAttributes& a) {
                    return static_cast<uint64_t>(a.instructionCount) * nv40::fpRegisterTime(a.registerCount);
                };
                const auto& best = simplified->fpAttrs;
                return time(fpAttrs) < time(best) ||
                       (time(fpAttrs) == time(best) && fpAttrs.registerCount < best.registerCount);
            };
            if (!simplified)
            {
                found = choice.number.size();
                if (ucode.ok && tryOtherForms && found > 0 && nv40::fpRegisterTime(fpAttrs.registerCount) > 1000)
                {
                    simplified = Compiled{std::move(irModule), std::move(ucode), fpAttrs, std::move(irDump)};
                    choice.none = true;
                    continue;
                }
            }
            else
            {
                const bool search = choice.none && ucode.ok &&
                                    fpAttrs.registerCount < simplified->fpAttrs.registerCount;
                if (choice.none && !search)
                    break;
                if (ucode.ok && better())
                    simplified = Compiled{std::move(irModule), std::move(ucode), fpAttrs, std::move(irDump)};
                choice.leaveOut = choice.none ? 0 : *choice.leaveOut + 1;
                choice.none = false;
                if (*choice.leaveOut < std::min(found, kMostTries))
                    continue;
                break;
            }
        }
        else
        {
            nv40::VpEmitResult r = nv40::emitVertexProgramEx(
                *irModule, ctx.entryName, ctx.compileOpts);
            ucode   = std::move(r.ucode);
            vpAttrs = r.attrs;
        }
        if (!ucode.ok && stage == ShaderStage::Fragment && fpConstCanon && fpCanonChanged)
        {
            fpConstCanon = false;
            continue;
        }
        if (!ucode.ok && loopsKept)
        {
            keepStaticLoops = false;
            fpConstCanon = true;
            continue;
        }
        if (!ucode.ok && stage == ShaderStage::Fragment &&
            (mergeEntryReturns ||
             (!mergeEntryReturnsTried && irBuilder.entryReturnsInsideIf())))
        {
            mergeEntryReturns = !mergeEntryReturns;
            mergeEntryReturnsTried = true;
            fpConstCanon = true;
            keepStaticLoops = true;
            continue;
        }
        break;
    }
    if (simplified)
    {
        irModule = std::move(simplified->irModule);
        ucode    = std::move(simplified->ucode);
        fpAttrs  = simplified->fpAttrs;
        irDump   = std::move(simplified->irDump);
    }
    if (!texMergeAllowed || (!texTrial && !ucode.ok))
        break;
    if (!texTrial && texWould == 0)
        break;                              // nothing to merge: the plain form stands, unbuilt trial
    if (!texTrial)
    {
        plain = Compiled{std::move(irModule), std::move(ucode), fpAttrs, std::move(irDump)};
        texTrial = true;
        ucode = nv40::UcodeOutput{};
        fpConstCanon = true;
        keepStaticLoops = true;
        mergeEntryReturns = false;
        mergeEntryReturnsTried = false;
        simplified.reset();
        choice = AlgebraicSimplification::Choice{};
        found = 0;
        continue;
    }
    const bool force = texMergeSetting && texMergeSetting[0] == '2';
    const bool built = texMerged > 0 && irModule && ucode.ok;
    // Above 17 registers a register has a known price (nv40::fpRegisterTime): there
    // the merged program may need more of them when it is still 5 percent faster.
    const auto estimate = [](const nv40::FpAttributes& a) {
        return static_cast<uint64_t>(a.instructionCount) * nv40::fpRegisterTime(a.registerCount);
    };
    const bool worthRegisters = built && nv40::fpRegisterTime(fpAttrs.registerCount) > 1000 &&
                                estimate(fpAttrs) * 105 <= estimate(plain->fpAttrs) * 100;
    const bool taken = built &&
                       (force || (fpAttrs.instructionCount <= plain->fpAttrs.instructionCount &&
                                  (fpAttrs.registerCount <= plain->fpAttrs.registerCount || worthRegisters)));
    // One line for whoever looks for it.  A trial that FAILED is the case to
    // watch: the merged program is the same program with fewer reads, so it
    // should build wherever the plain one does.
    if (std::getenv("RSX_FP_TEX_MERGE_REPORT") != nullptr && texMerged > 0)
    {
        if (!built)
            std::fprintf(stderr, "texture reads: trial FAILED (%s); the plain program is kept\n",
                         !irModule ? "it did not build"
                                              : ucode.diagnostics.empty() ? "it did not emit"
                                                                          : ucode.diagnostics.front().c_str());
        else
            std::fprintf(stderr, "texture reads: merged, %s: %u instructions and %u registers against %u and %u\n",
                         taken ? "taken" : "not taken",
                         unsigned(fpAttrs.instructionCount), unsigned(fpAttrs.registerCount),
                         unsigned(plain->fpAttrs.instructionCount), unsigned(plain->fpAttrs.registerCount));
    }
    if (!taken)
    {
        irModule = std::move(plain->irModule);
        ucode    = std::move(plain->ucode);
        fpAttrs  = plain->fpAttrs;
        irDump   = std::move(plain->irDump);
    }
    break;
    }
    if (simplifyTrial)
    {
        if (!irModule || !ucode.ok || fpAttrs.instructionCount + 1 >= unsimplified->fpAttrs.instructionCount ||
            !nv40::fragmentWorthIt(unsimplified->ucode, unsimplified->fpAttrs, ucode, fpAttrs))
        {
            irModule = std::move(unsimplified->irModule);
            ucode    = std::move(unsimplified->ucode);
            fpAttrs  = unsimplified->fpAttrs;
            irDump   = std::move(unsimplified->irDump);
        }
        break;
    }
    if (!simplifyTrialAllowed || !nothingsLeft || !irModule || !ucode.ok)
        break;
    unsimplified = Compiled{std::move(irModule), std::move(ucode), fpAttrs, std::move(irDump)};
    simplifyTrial = simplifyAll = true;
    tryOtherForms = otherFormsTried();
    ucode = nv40::UcodeOutput{};
    fpConstCanon = true;
    keepStaticLoops = true;
    mergeEntryReturns = false;
    mergeEntryReturnsTried = false;
    simplified.reset();
    choice = AlgebraicSimplification::Choice{};
    found = 0;
    texTrial = false;
    texMerged = 0;
    texWould = 0;
    plain.reset();
    }

    // Equal single-lane operations joined, and writes moved to a free lane in
    // the copy step: every choice above was made by the programs without the
    // joins and without the moves, as with both left out.  The build that won
    // is now taken in its joined form, and that in its moved form, which is
    // shorter and needs no more registers.  The moved form of the program
    // without joins is taken instead when it needs fewer registers than that,
    // or as many and no more instructions: where the joins gain nothing
    // beside the moves, the program keeps the bytes it has without the joins,
    // and a join never costs a register that the moves alone save.
    {
        // The joined form is built here, once, for the build that won: the
        // builds that lost would never have been read in it.
        if (stage == ShaderStage::Fragment && irModule && ucode.ok)
            nv40::joinFragmentProgramLanes(*irModule, ctx.entryName, ctx.compileOpts, ucode, fpAttrs);
        // So is the moved form, of the program without joins and of the
        // joined one.
        nv40::moveFragmentProgramLanes(ucode);
        const auto movedAlone = ucode.moved;
        if (const auto joined = ucode.joined)
        {
            fpAttrs = joined->attrs;
            ucode   = joined->ucode;
            nv40::moveFragmentProgramLanes(ucode);
        }
        if (const auto moved = ucode.moved)
        {
            fpAttrs = moved->attrs;
            ucode   = moved->ucode;
        }
        // Registers first, as in every choice between builds: with fewer
        // registers it is taken although the joined form is shorter.
        if (movedAlone && (movedAlone->attrs.registerCount < fpAttrs.registerCount ||
                           (movedAlone->attrs.registerCount == fpAttrs.registerCount &&
                            movedAlone->attrs.instructionCount <= fpAttrs.instructionCount)))
        {
            fpAttrs = movedAlone->attrs;
            ucode   = movedAlone->ucode;
        }
    }

    // Real IF blocks: once more for the program that won, since the choices
    // above compare lengths and a program with a block is longer.
    if (stage == ShaderStage::Fragment && ctx.compileOpts.ifBlocks != 0 && irModule && ucode.ok)
    {
        nv40::FpEmitResult r = nv40::emitFragmentProgramWithBlocks(*irModule, ctx.entryName, ctx.compileOpts);
        if (std::getenv("RSX_FP_IF_REPORT") != nullptr)
            std::fprintf(stderr, "if blocks: %d%s%s, %u instructions and %u registers against %u and %u\n", r.ifBlocks,
                         r.ucode.ok || r.ifBlocks == 0 ? "" : ", not built: ",
                         r.ucode.ok || r.ifBlocks == 0 || r.ucode.diagnostics.empty() ? "" : r.ucode.diagnostics.front().c_str(),
                         unsigned(r.attrs.instructionCount), unsigned(r.attrs.registerCount),
                         unsigned(fpAttrs.instructionCount), unsigned(fpAttrs.registerCount));
        if (r.ucode.ok)
        {
            ucode   = std::move(r.ucode);
            fpAttrs = r.attrs;
        }
    }

    if (flags.dumpIr)
    {
        std::cout << "-- IR -----------------------------------------------------------\n";
        std::cout << irDump;
        std::cout << "----------------------------------------------------------------\n";
    }

    if (!flags.quiet)
    {
        if (ast->entryPoint)
        {
            std::cout << "Entry point: " << ast->entryPoint->name << "\n";
        }
        std::cout << "Stage: "
                  << (stage == ShaderStage::Fragment ? "fragment" : "vertex")
                  << "\n";
        std::cout << "IR functions: " << irModule->functions.size() << "\n";
    }

    for (const auto& diag : ucode.diagnostics)
    {
        printRefusalLine(diag, !ucode.ok);
    }

    if (!ucode.ok)
    {
        std::fprintf(stderr, "NV40 emit failed: bailing out.\n");
        return 1;
    }
    if (flags.stats)
        printProgramStats(stage == ShaderStage::Fragment, ucode.words, fpAttrs);

    if (!ctx.containerOutPath.empty() && !ctx.cgbContainerOutPath.empty())
    {
        std::fprintf(stderr,
            "rsx-cg-compiler: --emit-container and --emit-cgb-container are mutually exclusive\n");
        return 1;
    }

    const std::string outPath =
        containerOut ? std::string("<memory>")
        : !ctx.cgbContainerOutPath.empty() ? ctx.cgbContainerOutPath : ctx.containerOutPath;
    const bool emitCompactCgb = !ctx.cgbContainerOutPath.empty();

    if (!outPath.empty())
    {
        std::vector<uint8_t>     containerBytes;
        std::vector<std::string> diagnostics;
        bool                     containerOk = false;

        if (stage == ShaderStage::Fragment)
        {
            cg_container::ContainerOptions copts;
            copts.alphakillSamplers = ctx.alphakillSamplers;
            cg_container::ContainerResult cr = emitCompactCgb
                ? cg_container::emitFragmentCompactCgb(
                    *irModule, ctx.entryName, ucode.words, fpAttrs, copts)
                : cg_container::emitFragmentContainer(
                    *irModule, ctx.entryName, ucode.words, fpAttrs, copts);
            containerBytes = std::move(cr.bytes);
            diagnostics    = std::move(cr.diagnostics);
            containerOk    = cr.ok;
        }
        else
        {
            cg_container::VpContainerResult cr = emitCompactCgb
                ? cg_container::emitVertexCompactCgb(
                    *irModule, ctx.entryName, ucode.words, vpAttrs)
                : cg_container::emitVertexContainer(
                    *irModule, ctx.entryName, ucode.words, vpAttrs);
            containerBytes = std::move(cr.bytes);
            diagnostics    = std::move(cr.diagnostics);
            containerOk    = cr.ok;
        }

        for (const auto& d : diagnostics)
            printRefusalLine(d, !containerOk);

        if (!containerOk)
        {
            std::fprintf(stderr,
                "rsx-cg-compiler: container emit failed for %s\n",
                ctx.inputFile.c_str());
            return 1;
        }
        if (containerOut)
        {
            *containerOut = std::move(containerBytes);
            return 0;
        }
        std::ofstream of(outPath, std::ios::binary | std::ios::trunc);
        if (!of)
        {
            std::fprintf(stderr,
                "rsx-cg-compiler: cannot open %s for writing\n",
                outPath.c_str());
            return 1;
        }
        of.write(reinterpret_cast<const char*>(containerBytes.data()),
                 static_cast<std::streamsize>(containerBytes.size()));
        if (!of)
        {
            std::fprintf(stderr, "rsx-cg-compiler: write failed\n");
            return 1;
        }
        return 0;
    }

    std::cout << "NV40 ucode words: " << ucode.words.size() << "\n";
    for (size_t w = 0; w < ucode.words.size(); ++w)
    {
        if ((w % 4) == 0) std::printf("  %3zu:", w / 4);
        std::printf(" %08x", ucode.words[w]);
        if ((w % 4) == 3) std::printf("\n");
    }
    return 0;
}

// --psgl-ffp-library <state.txt> -o <shaders.bin>
//
// Builds the PSGL fixed-function shader library that psgl-shader-builder
// used to build by running this compiler twice per mask.  The Cg for each
// mask comes from libPSGL's own ffp_emit.c; each program goes through the
// same compileProgram() a single-file compile uses, so the containers are
// the bytes `-p sce_vp_rsx --emit-container` / `-p sce_fp_rsx` would write.
//
// Layout (big-endian): "PSGLSHDR", u32 PSGL_SHADER_LIBRARY_VERSION, u32
// count, then per mask: u32 mask, u32 vp size, u32 fp size, vp bytes, fp
// bytes.  The state file holds one mask per line (strtoul base 0); '#'
// starts a comment and blank lines are skipped.  Nothing is written unless
// every mask compiles.
constexpr std::size_t kFfpSourceCapacity = 8192u;

void appendBe32(std::vector<uint8_t>& out, uint32_t value)
{
    out.push_back(static_cast<uint8_t>((value >> 24) & 0xffu));
    out.push_back(static_cast<uint8_t>((value >> 16) & 0xffu));
    out.push_back(static_cast<uint8_t>((value >> 8) & 0xffu));
    out.push_back(static_cast<uint8_t>(value & 0xffu));
}

// 1 = a mask, 0 = blank or comment, -1 = malformed.
int parseFfpMaskLine(char* line, uint32_t* mask)
{
    char* comment = std::strchr(line, '#');
    char* end = nullptr;
    unsigned long value;
    if (comment) *comment = '\0';
    while (*line == ' ' || *line == '\t' || *line == '\r' || *line == '\n')
        line++;
    if (*line == '\0') return 0;
    errno = 0;
    value = std::strtoul(line, &end, 0);
    if (errno || end == line || value > 0xfffffffful) return -1;
    while (*end == ' ' || *end == '\t' || *end == '\r' || *end == '\n')
        end++;
    if (*end != '\0') return -1;
    *mask = static_cast<uint32_t>(value);
    return 1;
}

bool compileFfpProgram(const std::string& name, const char* source,
                       CompilerContext::Profile profile,
                       std::vector<uint8_t>& container)
{
    CompilerContext ctx;
    ctx.inputFile = name;
    ctx.profile = profile;
    DriverFlags flags;
    flags.quiet = true;
    return compileProgram(ctx, source, flags, &container) == 0;
}

int runPsglFfpLibrary(const std::string& statePath, const std::string& outPath)
{
    std::FILE* state = std::fopen(statePath.c_str(), "rb");
    if (!state)
    {
        std::perror(statePath.c_str());
        return 1;
    }

    std::vector<uint8_t> library;
    const char magic[] = "PSGLSHDR";
    library.insert(library.end(), magic, magic + 8);
    appendBe32(library, PSGL_SHADER_LIBRARY_VERSION);
    const std::size_t countPos = library.size();
    appendBe32(library, 0u);

    uint32_t count = 0u;
    char line[256];
    while (std::fgets(line, sizeof(line), state))
    {
        uint32_t mask = 0u;
        const int parsed = parseFfpMaskLine(line, &mask);
        if (parsed < 0)
        {
            std::fprintf(stderr, "rsx-cg-compiler: invalid state line\n");
            std::fclose(state);
            return 1;
        }
        if (parsed == 0) continue;

        char vpSource[kFfpSourceCapacity];
        char fpSource[kFfpSourceCapacity];
        if (!psgl_ffp_state_mask_to_cg(mask, vpSource, sizeof(vpSource),
                                       fpSource, sizeof(fpSource)))
        {
            std::fprintf(stderr, "rsx-cg-compiler: unsupported mask 0x%08x\n", mask);
            std::fclose(state);
            return 1;
        }

        // The names psgl-shader-builder gave its temporary files in its
        // default work directory, so diagnostics read as they did.
        char vpName[64];
        char fpName[64];
        std::snprintf(vpName, sizeof(vpName), "./mask_%08x.vcg", mask);
        std::snprintf(fpName, sizeof(fpName), "./mask_%08x.fcg", mask);
        std::vector<uint8_t> vp;
        std::vector<uint8_t> fp;
        if (!compileFfpProgram(vpName, vpSource, CompilerContext::Profile::VertexRsx, vp) ||
            !compileFfpProgram(fpName, fpSource, CompilerContext::Profile::FragmentRsx, fp))
        {
            std::fprintf(stderr, "rsx-cg-compiler: mask 0x%08x failed to compile\n", mask);
            std::fclose(state);
            return 1;
        }
        appendBe32(library, mask);
        appendBe32(library, static_cast<uint32_t>(vp.size()));
        appendBe32(library, static_cast<uint32_t>(fp.size()));
        library.insert(library.end(), vp.begin(), vp.end());
        library.insert(library.end(), fp.begin(), fp.end());
        count++;
    }
    const bool readError = std::ferror(state) != 0;
    std::fclose(state);
    if (readError)
    {
        std::fprintf(stderr, "rsx-cg-compiler: cannot read %s\n", statePath.c_str());
        return 1;
    }
    for (int b = 0; b < 4; ++b)
        library[countPos + b] = static_cast<uint8_t>((count >> (24 - 8 * b)) & 0xffu);

    std::FILE* out = std::fopen(outPath.c_str(), "wb");
    if (!out)
    {
        std::perror(outPath.c_str());
        return 1;
    }
    const bool wrote =
        std::fwrite(library.data(), 1u, library.size(), out) == library.size();
    if (std::fclose(out) != 0 || !wrote)
    {
        std::fprintf(stderr, "rsx-cg-compiler: write failed: %s\n", outPath.c_str());
        return 1;
    }
    return 0;
}

// Parses everything after --psgl-ffp-library: one state file and -o <out>,
// in either order, and nothing else.
int psglFfpLibraryMain(int argc, char** argv, int first)
{
    std::string statePath;
    std::string outPath;
    bool bad = false;
    for (int i = first; i < argc && !bad; ++i)
    {
        const std::string arg = argv[i];
        if (arg == "-o" && i + 1 < argc && outPath.empty())
            outPath = argv[++i];
        else if (!arg.empty() && arg[0] != '-' && statePath.empty())
            statePath = arg;
        else
            bad = true;
    }
    if (bad || statePath.empty() || outPath.empty())
    {
        std::fprintf(stderr,
            "usage: rsx-cg-compiler --psgl-ffp-library <state.txt> -o <shaders.bin>\n");
        return 2;
    }
    return runPsglFfpLibrary(statePath, outPath);
}

}  // namespace

int main(int argc, char** argv)
{
    CompilerContext ctx;
    DriverFlags flags;
    // The NV40 shape matcher that --legacy-lowering and RSXCG_GENERAL=0
    // used to select has been removed; the general lowering is the only
    // back end.  Asking for the matcher is refused by name rather than
    // ignored, so a script that relied on it learns why its output
    // changed instead of silently getting the other path.
    const char* generalEnv = std::getenv("RSXCG_GENERAL");
    if (generalEnv && std::strcmp(generalEnv, "0") == 0)
    {
        std::fprintf(stderr,
            "rsx-cg-compiler: RSXCG_GENERAL=0 selected the legacy NV40 shape "
            "matcher, which has been removed; the general lowering is the "
            "only back end.  Unset RSXCG_GENERAL.\n");
        return 1;
    }

    if (argc >= 2 && std::strcmp(argv[1], "--psgl-ffp-library") == 0)
        return psglFfpLibraryMain(argc, argv, 2);

    int i = 1;
    while (i < argc)
    {
        const std::string arg = argv[i];
        if (arg == "-h" || arg == "--help")
        {
            usage();
            return 0;
        }
        else if (arg == "-V" || arg == "--version")
        {
            std::printf("rsx-cg-compiler %s\n", RSX_CG_COMPILER_VERSION);
            return 0;
        }
        else if ((arg == "-p" || arg == "--profile") && i + 1 < argc)
        {
            const std::string p = argv[++i];
            if (p == "sce_fp_rsx" || p == "sce_fp_psp2")
                ctx.profile = CompilerContext::Profile::FragmentRsx;
            else if (p == "sce_vp_rsx" || p == "sce_vp_psp2")
                ctx.profile = CompilerContext::Profile::VertexRsx;
            else
            {
                std::fprintf(stderr, "rsx-cg-compiler: unknown profile '%s'\n", p.c_str());
                return 1;
            }
        }
        else if ((arg == "-e" || arg == "--entry") && i + 1 < argc)
        {
            ctx.entryName = argv[++i];
        }
        else if (arg == "-I" && i + 1 < argc)
        {
            ctx.includeDirs.emplace_back(argv[++i]);
        }
        else if (arg == "-D" && i + 1 < argc)
        {
            // "-D NAME" and "-D NAME=VALUE", the separated form the C
            // compilers also accept.  addDefine validates the name.
            addDefine(ctx, argv[++i]);
        }
        else if (arg == "-D")
        {
            // A bare -D with nothing after it: addDefine refuses an empty
            // spec with the "needs a name" message and exit 1.
            addDefine(ctx, std::string());
        }
        else if (arg.rfind("-D", 0) == 0 && arg.size() > 2)
        {
            // "-DNAME" and "-DNAME=VALUE", the attached form.
            addDefine(ctx, arg.substr(2));
        }
        else if (arg == "--no-stdlib")
        {
            ctx.noStdLib = true;
        }
        else if (arg == "--dump-ast")
        {
            flags.dumpAst = true;
        }
        else if (arg == "--stats")
        {
            flags.stats = true;
        }
        else if (arg == "--dump-ir")
        {
            flags.dumpIr = true;
        }
        else if (arg == "--dump-preprocess")
        {
            flags.dumpPreprocess = true;
        }
        else if (arg == "--emit-container" && i + 1 < argc)
        {
            ctx.containerOutPath = argv[++i];
        }
        else if (arg == "--emit-cgb-container" && i + 1 < argc)
        {
            ctx.cgbContainerOutPath = argv[++i];
        }
        else if (arg == "--general-lowering")
        {
            // A no-op alias for one release, so every script, CI line
            // and rig column that names the path it wanted keeps
            // working.
        }
        else if (arg == "--legacy-lowering")
        {
            std::fprintf(stderr,
                "rsx-cg-compiler: --legacy-lowering selected the NV40 shape "
                "matcher, which has been removed; the general lowering is "
                "the only back end.  Drop the flag.\n");
            return 1;
        }
        else if (arg == "-O0" || arg == "--O0")
        {
            ctx.compileOpts.opt = rsx_cg::OptLevel::O0;
        }
        else if (arg == "-O1" || arg == "--O1")
        {
            ctx.compileOpts.opt = rsx_cg::OptLevel::O1;
        }
        else if (arg == "-O2" || arg == "--O2")
        {
            ctx.compileOpts.opt = rsx_cg::OptLevel::O2;
        }
        else if (arg == "-O3" || arg == "--O3")
        {
            ctx.compileOpts.opt = rsx_cg::OptLevel::O3;
        }
        else if (arg == "-O4" || arg == "--O4")
        {
            ctx.compileOpts.opt = rsx_cg::OptLevel::O4;
        }
        else if (arg == "--simplify-all")
        {
            ctx.compileOpts.simplifyAll = true;
        }
        else if (arg == "--fastmath")
        {
            ctx.compileOpts.fastmath = true;
        }
        else if (arg == "--nofastmath")
        {
            ctx.compileOpts.fastmath = false;
        }
        else if (arg == rsx_cg::kListExtensionsFlag)
        {
            std::size_t count = 0;
            const rsx_cg::ExtensionInfo* table = rsx_cg::allExtensions(count);
            for (std::size_t n = 0; n < count; ++n)
                std::printf("%s\t%s\n", table[n].name, table[n].summary);
            return 0;
        }
        else if (arg.compare(0, std::strlen(rsx_cg::kExtensionFlagPrefix),
                             rsx_cg::kExtensionFlagPrefix) == 0)
        {
            // Validated HERE, before any file is read: an unknown name is a
            // refusal in its own right, not something to tolerate and then
            // fail on later for a reason that has nothing to do with it.
            // One name per flag, exact spelling; there is no "all".
            const std::string name = arg.substr(std::strlen(rsx_cg::kExtensionFlagPrefix));
            const rsx_cg::ExtensionInfo* info = rsx_cg::findExtension(name);
            if (!info)
            {
                std::fprintf(stderr,
                    "rsx-cg-compiler: unknown extension '%s'; supported:",
                    name.c_str());
                std::size_t count = 0;
                const rsx_cg::ExtensionInfo* table = rsx_cg::allExtensions(count);
                for (std::size_t n = 0; n < count; ++n)
                    std::fprintf(stderr, " %s", table[n].name);
                std::fprintf(stderr, " (%s)\n", rsx_cg::kListExtensionsFlag);
                return 1;
            }
            ctx.extensions.enable(info->id);
        }
        else if (arg == "--extension")
        {
            std::fprintf(stderr,
                "rsx-cg-compiler: --extension needs =<name>, as in %sbom; see %s\n",
                rsx_cg::kExtensionFlagPrefix, rsx_cg::kListExtensionsFlag);
            return 1;
        }
        else if (!arg.empty() && arg[0] == '-')
        {
            std::fprintf(stderr, "rsx-cg-compiler: unknown option '%s'\n", arg.c_str());
            usage();
            return 1;
        }
        else
        {
            if (!ctx.inputFile.empty())
            {
                std::fprintf(stderr, "rsx-cg-compiler: only one input file allowed\n");
                return 1;
            }
            ctx.inputFile = arg;
        }
        ++i;
    }

    if (ctx.inputFile.empty())
    {
        usage();
        return 1;
    }

    std::string sourceCode = slurpFile(ctx.inputFile);
    return compileProgram(ctx, sourceCode, flags, nullptr);
}
