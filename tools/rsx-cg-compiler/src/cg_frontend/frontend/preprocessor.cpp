#include "preprocessor.h"
#include <cstring>
#include <cstdlib>
#include <ctime>
#include <cstdio>
#include <memory>
#include <cctype>
#include <cerrno>
#include <stdexcept>
#include <functional>
#include <sstream>
#include <filesystem>
#include <regex>
#include <algorithm>
#include <deque>
#include <iterator>
#include <set>
#include <iostream>
#include "../../native_path.h"

Preprocessor::Preprocessor()
	: currentProcessingFile(""), noLineMarkers(false), keepComments(false)
{
	initBuiltinMacros();
}

// The line after a bare `# 0` is line -1 for __LINE__.  A message names it
// 65535, as the established compiler does.
static int messageLine(int line) { return line < 0 ? 65535 : line; }

void Preprocessor::addIncludePath(const std::string& path)
{
	includePaths.push_back(path);
}

// Write (or rewrite) one of the bindings the DRIVER owns, unless the source
// has taken the name over.  Called per file for __FILE__ and per line for
// __LINE__, so it is also what restores the binding after a #undef - which is
// exactly the established compiler's behaviour: `#undef __LINE__` stops the name being
// "defined" and does NOT stop it expanding.
void Preprocessor::setDriverMacro(const std::string& name, const Token& value)
{
	auto it = macros.find(name);
	if (it != macros.end() && it->second.countsAsDefined)
		return;   // the SOURCE defined this name; its binding wins outright
	MacroDefinition& macro = macros[name];
	macro.name = name;
	macro.isFunctionLike = false;
	macro.isVariadic = false;
	macro.countsAsDefined = false;
	macro.bodyFailedToTokenise = false;
	macro.replacementList.clear();
	macro.replacementList.push_back(value);
}

void Preprocessor::defineMacro(const std::string& name, const std::string& value)
{
	MacroDefinition macro;
	macro.name = name;
	macro.isFunctionLike = false;
	macro.isVariadic = false;

	// Tokenize the value
	if(!value.empty())
	{
		Lexer lexer(value);
		macro.replacementList = lexer.tokenize();

		// Remove any trailing EOF token
		if(!macro.replacementList.empty() && macro.replacementList.back().type == TokenType::END_OF_FILE)
		{
			macro.replacementList.pop_back();
		}
	}

	macros[name] = macro;
}

void Preprocessor::defineMacro(const std::string& definition)
{
	// Parse "NAME=VALUE" format
	size_t eqPos = definition.find('=');
	if (eqPos != std::string::npos) 
	{
		std::string name = definition.substr(0, eqPos);
		std::string value = definition.substr(eqPos + 1);
		defineMacro(trim(name), value);
	} 
	else 
	{
		defineMacro(trim(definition), "1");
	}
}

void Preprocessor::setNoLineMarkers(bool value)
{
	noLineMarkers = value;
}

void Preprocessor::setKeepComments(bool value)
{
	keepComments = value;
}

void Preprocessor::setSourceTextHook(SourceTextHook hook)
{
	sourceTextHook_ = std::move(hook);
}

std::string Preprocessor::process(const std::string& source, const std::string& filename)
{
	// Phase 1: Handle backslash-newline continuation (line splicing)
	// This joins physical lines ending with '\' into logical lines
	// The counts come back so the logical line below can advance by the
	// number of SOURCE lines each spliced line ate, not by one.
	std::vector<int> physicalLinesPerSpliced;
	std::string splicedSource = spliceLines(source, &physicalLinesPerSpliced);

	// If comments should be removed (-C not set), strip them up-front while preserving newlines
	const std::string& inputSource = keepComments ? splicedSource : stripCommentsPreserveNewlines(splicedSource, physicalLinesPerSpliced);

	std::istringstream input(inputSource);
	std::string output;
	std::string line;
	int lineNum = 1;

	// Set current processing file
	currentProcessingFile = filename;

	// Update __FILE__ macro
	setDriverMacro("__FILE__",
		{ TokenType::STRING, "\"" + filename + "\"", 0, 0, filename });

	// Add to included files for dependency tracking
	includedFiles.insert(filename);

	bool inBlockComment = false; // Only used when keepComments == true

	// process() runs on the COMPOSED unit - the builtin header, the driver's
	// markers and the user's source, one string - so lineNum counts lines of
	// that stream and is not the line anyone wrote.  Two things followed from
	// using it as if it were: a directive line and every line inside an
	// inactive conditional are CONSUMED and emit nothing, so each one shifted
	// the text below it by a line, and the marker handleInclude() emits on the
	// way back out of an include named a composed-stream line, which put the
	// following code back where it started.  Track the LOGICAL position
	// instead - the file and line the text claims, updated from the markers we
	// pass through - and emit a marker wherever the emitted text stops being
	// contiguous with it (diagnostic-source-location).
	int logicalLine = 1;
	std::string logicalFile = filename;
	int nextEmittedLine = 1;
	size_t splicedIndex = 0;
	std::string nextEmittedFile = filename;

	while (std::getline(input, line))
	{
		// Update __LINE__ macro
		setDriverMacro("__LINE__",
			{ TokenType::NUMBER, std::to_string(logicalLine), logicalLine, 0, logicalFile });

		// Check if we're in an active conditional block
		bool active = true;
		if(!conditionalStack.empty())
		{
			active = conditionalStack.top().active;
		}

		std::string trimmedLine = trim(line);
		if(trimmedLine.size() > 0 && trimmedLine[0] == '#')
		{
			// A marker we are passing through REPLACES the logical position
			// rather than advancing it - it names the line of what follows.
			//
			// Unless it is SKIPPED.  A marker inside an inactive block names
			// nothing: processDirective suppresses it, no text it describes is
			// ever emitted, and adopting it renamed and renumbered the live
			// source that followed the #endif - `#if 0 / #line 900 "hidden.h"
			// / #endif` reported the next line as hidden.h:901.  A skipped
			// marker is just another consumed line and advances the position
			// by one like any other.
			int markerLine = 0;
			std::string markerFile;
			bool bare = false;
			const bool isMarker =
				Lexer::parseLineMarker(trimmedLine, markerLine, markerFile, &bare);
			processDirective(trimmedLine, output, logicalFile, logicalLine);
			if (isMarker && active)
			{
				// A marker WITH a file name names the line of the text that
				// follows it (the C rule).  A marker WITHOUT one names the line
				// of the directive itself on the established compiler, so the
				// next line is one less than the marker says - `#line 7` gives
				// __LINE__ 6 on the next line.  Match it.
				// Anything after the number counts like a file name there.
				logicalLine = bare ? markerLine - 1 : markerLine;
				if (!markerFile.empty())
					logicalFile = markerFile;
				// The marker itself is in the output too, and its reader takes
				// the number as it stands.
				nextEmittedLine = markerLine;
				nextEmittedFile = logicalFile;
				splicedIndex++;
				lineNum++;
				continue;
			}
		}
		else if (active)
		{
			// TRACKING is unconditional; EMITTING a marker is not.  A caller
			// that asked for no line markers gets none - the option exists so
			// the output can be fed to something that does not understand
			// them, and a marker this function invented is no more welcome
			// there than one it passed through.  handleInclude has always
			// gated its own the same way.
			if (!noLineMarkers &&
				(logicalLine != nextEmittedLine || logicalFile != nextEmittedFile))
			{
				output += "#line " + std::to_string(messageLine(logicalLine)) + " \"" + logicalFile + "\"\n";
			}
			if (keepComments)
			{
				// Expand macros only in code segments; preserve comments verbatim
				std::string expanded = expandWithCommentsAware(line, inBlockComment, logicalFile, logicalLine);
				output += expanded + "\n";
			}
			else
			{
				// Comments were stripped globally; just expand
				std::string expandedLine = expandMacros(line, logicalFile, logicalLine);
				output += expandedLine + "\n";
			}
			nextEmittedLine = messageLine(logicalLine) + 1;
			nextEmittedFile = logicalFile;
		}

		logicalLine += (splicedIndex < physicalLinesPerSpliced.size())
					  ? physicalLinesPerSpliced[splicedIndex]
					  : 1;
		splicedIndex++;
		lineNum++;
	}

	// ONE CONDITIONAL STACK PER TRANSLATION UNIT, not per file.  The
	// established compiler lets an included file end inside an open #if: the block
	// simply continues in the includer, whose next #else/#endif binds to
	// it, and an open block at the end of the whole unit is closed
	// silently.  Only a block still SKIPPING at the end of the unit draws
	// a warning, because it swallowed everything after it - the entry
	// included - and the parser's refusal that follows would otherwise be
	// unexplained.  Refusing here instead was wrong twice over: libretro's
	// compat_macros.inc never closes its include guard and every shader in
	// that corpus includes it (include-preprocessor-state).
	if (includeDepth == 0 && !conditionalStack.empty() && !conditionalStack.top().active)
	{
		std::cerr << filename << ": warning: unmatched #if - the rest of the unit was skipped\n";
	}

	return output;
}

const std::set<std::string> Preprocessor::getIncludedFiles() const
{
	return includedFiles;
}

void Preprocessor::initBuiltinMacros()
{
	// __LINE__ and __FILE__ are handled dynamically during processing
	defineMacro("__LINE__", "");
	defineMacro("__FILE__", "");

	// __DATE__ and __TIME__ are LAZY: an empty binding is installed now, and
	// ensureDateAndTimeMacros() fills it in the first time the expander
	// substitutes one of the two (directly or from inside another macro's
	// body).  Like GCC, SOURCE_DATE_EPOCH is read only then, so a shader that
	// never expands the date compiles even when the variable is invalid.
	defineMacro("__DATE__", "");
	defineMacro("__TIME__", "");

	// These four EXPAND but do not count as defined - see countsAsDefined.
	// __CGC__ and __SCE_CGC__ below are ordinary macros and keep the default.
	for (const char* driverOwned : { "__LINE__", "__FILE__", "__DATE__", "__TIME__" })
		macros[driverOwned].countsAsDefined = false;
	
	// Target-identification macros. Beyond the standard __LINE__/__FILE__/
	// __DATE__/__TIME__ above, the established compiler predefines __CGC__ and __SCE_CGC__,
	// both 20000 (measured 2026-09-14 on the established compiler); of the names checked,
	// __CG__, _CG_, _CGC_, CGC, __psp2__, __SCE__, __STDC__ and
	// __STDC_VERSION__ are NOT defined.
	// The Vita compiler's PSVita set is gone on purpose: a shader that tests one of
	// those names must take the same branch it takes on the established compiler. The
	// SDK's SpuRender shaders test __CGC__ and fall into their PPU/SPU enum
	// branch without it (preprocessor-predefined-macros).
	defineMacro("__CGC__", "20000");
	defineMacro("__SCE_CGC__", "20000");
}

void Preprocessor::ensureDateAndTimeMacros()
{
	if (dateAndTimeEnsured_)
		return;

	// Read SOURCE_DATE_EPOCH (or, unset, the clock) once per Preprocessor
	// run.  Invalid forms are refused here, when a shader actually expands
	// the date or time, not in the constructor where they would break every
	// compile.
	//
	// Format: a non-negative base-10 integer, like GCC, up to GCC's bound
	// 253402300799 (the end of year 9999).
	//
	// The UTC calendar fields are computed here rather than with gmtime_r /
	// gmtime_s: MSVC's gmtime_s refuses any time past year 3000, so the same
	// SOURCE_DATE_EPOCH would expand on a Linux host and fail on a Windows one.
	long long epoch = 0;
	const char* env = std::getenv("SOURCE_DATE_EPOCH");
	if (env != nullptr)
	{
		char* end = nullptr;
		errno = 0;
		const long long v = std::strtoll(env, &end, 10);
		if (end == env || *end != '\0' || errno == ERANGE || v < 0)
			throw std::runtime_error(
				"rsx-cg-compiler: SOURCE_DATE_EPOCH is set but not a "
				"valid non-negative integer: \"" + std::string(env) + "\"");
		if (v > 253402300799LL)
			throw std::runtime_error(
				"rsx-cg-compiler: SOURCE_DATE_EPOCH \"" + std::string(env) +
				"\" is past the end of year 9999 (maximum 253402300799)");
		epoch = v;
	}
	else
	{
		const time_t now = time(nullptr);
		if (now < 0)
			throw std::runtime_error("rsx-cg-compiler: the system clock is unavailable; cannot expand __DATE__/__TIME__");
		epoch = static_cast<long long>(now);
	}

	// Days since 1970-01-01 to a proleptic Gregorian date, counting in
	// 400-year eras that start on March 1 (so the leap day ends each year).
	// epoch is non-negative here, so plain division and remainder suffice.
	const long long days = epoch / 86400;
	const int secOfDay = static_cast<int>(epoch % 86400);
	const long long z = days + 719468;                   // days since 0000-03-01
	const long long era = z / 146097;
	const long long doe = z - era * 146097;              // [0, 146096]
	const long long yoe = (doe - doe / 1460 + doe / 36524 - doe / 146096) / 365;  // [0, 399]
	const long long doy = doe - (365 * yoe + yoe / 4 - yoe / 100);  // [0, 365]
	const long long mp = (5 * doy + 2) / 153;            // March = 0
	const int mday = static_cast<int>(doy - (153 * mp + 2) / 5 + 1);
	const int mon = static_cast<int>(mp < 10 ? mp + 2 : mp - 10);  // January = 0
	const int year = static_cast<int>(yoe + era * 400 + (mon <= 1 ? 1 : 0));

	static const char* monthNames[] = {
		"Jan", "Feb", "Mar", "Apr", "May", "Jun",
		"Jul", "Aug", "Sep", "Oct", "Nov", "Dec"
	};

	// The day is space-padded (" %2d" gives the leading-space field) in the
	// C standard __DATE__ format "Mmm dd yyyy": day 1 is "Jan  1 1970"
	// (a single separator space plus the pad space, not "Jan 01 1970").
	// 32 bytes, so no format-truncation warning can fire.
	char dateStr[32];
	snprintf(dateStr, sizeof dateStr, "%s %2d %04d",
	         monthNames[mon], mday, year);

	char timeStr[32];
	snprintf(timeStr, sizeof timeStr, "%02d:%02d:%02d",
	         secOfDay / 3600, secOfDay / 60 % 60, secOfDay % 60);

	// Fill only the bindings that are still the driver's.  A source #define
	// of either name keeps its own binding, and a name the source #undef'd
	// stays gone: no binding is inserted here, which also keeps the
	// expander's reference to the binding it is substituting valid.
	const std::pair<const char*, std::string> values[] = {
		{ "__DATE__", std::string("\"") + dateStr + "\"" },
		{ "__TIME__", std::string("\"") + timeStr + "\"" },
	};
	for (const auto& [name, value] : values)
	{
		auto it = macros.find(name);
		if (it == macros.end() || it->second.countsAsDefined)
			continue;
		it->second.replacementList.assign(1, Token{ TokenType::STRING, value, 0, 0, "" });
	}

	dateAndTimeEnsured_ = true;
}

// ONE predicate for both spellings, because the established compiler has #ifdef and
// #if defined agree on every cell, and two nearly-identical predicates is how
// they stop agreeing (preprocessor-defined-operator).  It asks the BINDING, never the name - see
// MacroDefinition::countsAsDefined for the measured table.
template <class Map>
bool isDefinedMacro(const Map& macros, const std::string& name)
{
	const auto it = macros.find(name);
	return it != macros.end() && it->second.countsAsDefined;
}

void Preprocessor::processDirective(const std::string& directive, std::string& output, const std::string& currentFile, int lineNum)
{
	// Parse directive
	std::istringstream iss(directive);
	std::string first, cmd;
	iss >> first;

	if(first.empty() || first[0] != '#')
	{
		throw std::runtime_error("Invalid preprocessor directive: " + directive);
	}

	// Handle forms like "#line", "#include", etc. (no space)
	if(first.size() > 1)
	{
		cmd = first.substr(1); // e.g. "#include" -> "include"
	}
	else
	{
		iss >> cmd;
	}

	// THE DIRECTIVE NAME ENDS AT THE FIRST NON-IDENTIFIER CHARACTER, not at
	// the first space.  `#if(SAMPLE_COUNT > 1)` is a directive named `if`
	// whose expression happens to start with a parenthesis, and taking the
	// whole whitespace-delimited token made the name `if(SAMPLE_COUNT` and
	// reported it as an unknown directive - 20 Cell OS sources, all
	// of them shapes the established compiler compiles.
	//
	// Measured against the established compiler rather than assumed, because the
	// obvious rule is too permissive in one direction:
	//
	//   #if(N > 1)     accepted        #elif(N > 1)   accepted
	//   #endif(N)      accepted        #ifdef(N)      REFUSED, C0105
	//                                                 "Syntax error in #ifdef"
	//
	// So `ifdef` IS recognised as the name - the established compiler reports a
	// SYNTAX error in it, not the C0104 "Unknown pre-processor directive"
	// it gives for `#frobnicate`.  The name is parsed the same way in every
	// case; what differs is that `#ifdef` then requires an identifier and
	// `(N)` is not one.  Splitting the name off here reproduces both: the
	// expression directives get their `(`, and processIfdef's own regex
	// still refuses `(N)` by name.
	//
	// A `#` without a name takes the path of `#line`: `# 30` and `# 30 "file"`
	// are line markers, and the established compiler ignores `#` alone and
	// `# !!`.
	if(cmd.empty() || (!std::isalpha(static_cast<unsigned char>(cmd[0])) && cmd[0] != '_'))
	{
		cmd = "line";
	}
	else
	{
		size_t n = 0;
		while (n < cmd.size() &&
		       (std::isalnum(static_cast<unsigned char>(cmd[n])) || cmd[n] == '_'))
			++n;
		if (n == 0)
		{
			throw std::runtime_error("Invalid preprocessor directive: " + directive);
		}
		cmd.resize(n);
	}

	// From here on, 'cmd' is the directive name 

	if (cmd == "include")
	{
		processInclude(directive, output, currentFile, lineNum);
	}
	else if (cmd == "define")
	{
		if(conditionalStack.empty() || conditionalStack.top().active)
			processDefine(directive, currentFile, lineNum);
	}
	else if (cmd == "undef")
	{
		if(conditionalStack.empty() || conditionalStack.top().active)
			processUndef(directive);
	}
	else if (cmd == "ifdef")
	{
		processIfdef(directive, false);
	}
	else if (cmd == "ifndef")
	{
		processIfdef(directive, true);
	}
	else if (cmd == "if")
	{
		processIf(directive);
	}
	else if (cmd == "elif")
	{
		processElif(directive);
	}
	else if (cmd == "else")
	{
		processElse();
	}
	else if (cmd == "endif")
	{
		processEndif();
	}
	else if (cmd == "pragma")
	{
		if(conditionalStack.empty() || conditionalStack.top().active)
			processPragma(directive, output);
	}
	else if (cmd == "line")
	{
		if (conditionalStack.empty() || conditionalStack.top().active)
		{
			// A marker is passed through; any other line that starts with # and
			// no name says nothing, as on the established compiler.
			int markerLine = 0;
			std::string markerFile;
			std::string reason;
			if (Lexer::parseLineMarker(directive, markerLine, markerFile, nullptr, &reason))
				output += directive + "\n";
			else if (!reason.empty())
				throw std::runtime_error(currentFile + ":" + std::to_string(messageLine(lineNum)) + ": " + reason);
		}
	}
	else if (cmd == "error")
	{
		if (conditionalStack.empty() || conditionalStack.top().active)
		{
			std::string errorMsg = directive.substr(directive.find("error") + 5);
			throw std::runtime_error("Preprocessor Error Directive at " + currentFile + ":" + std::to_string(messageLine(lineNum)) + ": " + trim(errorMsg));
		}
	}
	else if(cmd == "warning")
	{
		if (conditionalStack.empty() || conditionalStack.top().active)
		{
			std::string warningMsg = directive.substr(directive.find("warning") + 7);
			// Just print a warning to stderr
			std::cerr << "Preprocessor Warning at " << currentFile << ":" << messageLine(lineNum) << ": " << trim(warningMsg) << std::endl;
		}
	}
	else
	{
		if(conditionalStack.empty() || conditionalStack.top().active)
			throw std::runtime_error("Unknown Preprocessor Directive: " + cmd);
	}
}

void Preprocessor::processInclude(const std::string& directive, std::string& output, const std::string& currentFile, int lineNum)
{
	// early out if not in active conditional
	if (!conditionalStack.empty() && !conditionalStack.top().active)
		return;

	// Extract filename
	std::smatch match;
	static const std::regex includeRegex(R"(#\s*include\s*([<"])([^>"]+)[>"])");

	if (std::regex_search(directive, match, includeRegex))
	{
		bool isSystem = (match[1] == "<");
		std::string filename = match[2];

		// Locate the file: next to the file that is really read.  currentFile
		// is the name for messages, which a #line can change.
		std::string filepath = findIncludeFile(filename, isSystem, currentProcessingFile);
		if (filepath.empty())
		{
			throw std::runtime_error(currentFile + ":" + std::to_string(messageLine(lineNum)) + ": Cannot find include file: " + filename);
		}

		if(includeGuards.count(filepath) > 0)
		{
			// Already included with #pragma once
			return;
		}

		const std::string savedFile = currentProcessingFile;
		currentProcessingFile = filepath;

		std::string fileContent = readFile(filepath);

		if (!noLineMarkers)
		{
			output += "#line 1 \"" + filepath + "\"\n";
		}

		// Process the included file IN THIS OBJECT.  It used to run in a
		// copy, which threw away everything the header did to the state:
		// every macro a header defined was invisible to the file that
		// included it, and a conditional left open at the header's end
		// was an error rather than a block that continues in the includer
		// (include-preprocessor-state).  Only the current-file name is per file; the
		// macro table, the conditional stack and the include set are the
		// unit's.
		// process() rebinds __FILE__ to the file it is given, so the
		// includer's binding is saved here and put back on return - the
		// text after the #include is the includer's again, whatever the
		// header said its name was.  __LINE__ needs nothing: it is rebound
		// on every line.
		const MacroDefinition savedFileMacro = macros["__FILE__"];
		includeDepth++;
		std::string processedContent;
		try
		{
			processedContent = process(fileContent, filepath);
		}
		catch (...)
		{
			includeDepth--;
			currentProcessingFile = savedFile;
			macros["__FILE__"] = savedFileMacro;
			throw;
		}
		includeDepth--;
		currentProcessingFile = savedFile;
		macros["__FILE__"] = savedFileMacro;
		output += processedContent;

		if(!noLineMarkers)
		{
			output += "#line " + std::to_string(lineNum + 1) + " \"" + currentFile + "\"\n";
		}

	}
	else
	{
		throw std::runtime_error("Malformed #include directive at " + currentFile + ":" + std::to_string(messageLine(lineNum)));
	}
}

void Preprocessor::processDefine(const std::string& directive, const std::string& currentFile, int lineNum)
{
	// Extract macro definition
	std::smatch match;
	// A MACRO IS FUNCTION-LIKE ONLY WHEN "(" IMMEDIATELY FOLLOWS THE NAME.
	// With any space or tab between them the parenthesis is the first
	// character of an OBJECT-LIKE body, and this pattern used to allow
	// \s* there - so `#define fPI		(3.14159f)` was read as a function-like
	// macro whose one parameter is named "3.14159f", a bare fPI never
	// expanded, and eighteen existing shaders died on "undeclared identifier".
	// The rule changes what the BODY IS, not merely whether we accept:
	// `#define K (x) (2.0)` is object-like with body "(x) (2.0)" and the
	// established compiler expands it and then fails on the undefined x (C1008),
	// which is the cell that proves it (macro-parenthesis-adjacency).
	static const std::regex defineRegex(R"(#\s*define\s+(\w+)(\(([^)]*)\))?[ \t]*(.*))");

	if (std::regex_search(directive, match, defineRegex))
	{
		MacroDefinition macro;
		macro.name = match[1];

		// A FORM FEED OR VERTICAL TAB IS NOT A SEPARATOR - IT IS INVALID INPUT.
		// The whitespace rule above deliberately stopped treating everything
		// \s matches as separating the name from the body, and \f and \v were
		// the two characters where that mattered: `#define K<FF>(1.0)` used to
		// be read as function-like (so a bare K refused, which happened to
		// agree with the established compiler) and became object-like (so it ACCEPTED,
		// which does not). Found in review on the first revision.
		//
		// Measured: the established compiler refuses \f and \v ANYWHERE in a source, not
		// only in a directive - `return<FF>t*2.0;` in ordinary code is
		// "error C0000: syntax error, unexpected $undef" just the same. So
		// this is not a #define rule at all, and the general form is carded;
		// what is fixed here is the acceptance THIS slice introduced.
		//     #define<FF>K (1.0)    C0105   (before the name)
		//     #define K<FF>(1.0)    C0000   (between name and body)
		//     #define K (1.0<FF>)   C0000   (inside the body)
		// No file in either census population contains either character - 923
		// shader sources and headers scanned, zero hits - so nothing that
		// compiles today stops compiling.
		{
			// ONLY BEFORE THE NAME. A form feed there is a DIRECTIVE syntax
			// error on the established compiler and is reported even when the macro is
			// never used:
			//     #define<FF>UNUSED (1.0)   C0105, with no use anywhere
			// Everywhere else a form feed only matters when it reaches the
			// TOKEN STREAM, which is the lexer's business and not this
			// function's - my first version refused the whole directive and so
			// refused `#define UNUSED_MACRO (1.0<FF>)`, which the established compiler
			// ACCEPTS because that body is never tokenised (a reviewer asked for
			// exactly this qualification before I claimed "anywhere").
			const size_t defineEnd = directive.find("define");
			if (defineEnd != std::string::npos)
			{
				const size_t nameStart =
					directive.find_first_not_of(" \t\f\v", defineEnd + 6);
				if (nameStart != std::string::npos &&
				    directive.find_first_of("\f\v", defineEnd + 6) < nameStart)
				{
					throw std::runtime_error(
						"error C0105: Syntax error in #define");
				}
			}
		}

		// A PARAMETER LIST THAT DOES NOT PARSE IS AN ERROR IN THE DEFINITION,
		// not in whatever the body turns out to say.  Measured, both no-space
		// forms:
		//     #define K(3.14159f)   error C0105: Syntax error in #define
		//     #define K(            error C0105: Syntax error in #define
		// Without this the first is a function-like macro with a parameter
		// literally named "3.14159f" that no call can ever supply, and the
		// second falls through to an object-like body of "(" - both then
		// refuse for some unrelated reason further downstream, which is a
		// worse answer than the established compiler's even though the verdict matches.
		{
			const std::string after = match.suffix().str();
			const size_t nameEnd = static_cast<size_t>(match.position(1)) +
			                       match[1].str().size();
			const bool touchesParen =
				nameEnd < directive.size() && directive[nameEnd] == '(';
			if (touchesParen && !match[2].matched)
			{
				// touching '(' but the group did not match: no ')' on the line
				throw std::runtime_error("error C0105: Syntax error in #define");
			}
		}

		// Check for function-like macro parameters
		if(match[2].matched)
		{
			macro.isFunctionLike = true;
			// match[3] is the content inside the parentheses (without the parens themselves)
			std::string paramsStr = match[3];

			if (!paramsStr.empty())
			{
				macro.parameters = tokenizeParams(paramsStr);

				for (const std::string& param : macro.parameters)
				{
					const std::string p = trim(param);
					if (p == "..." ) continue;
					// A trailing "name..." is the GNU named-variadic spelling
					// and is handled below; strip it before the check.
					const std::string base =
						(p.size() > 3 && p.compare(p.size() - 3, 3, "...") == 0)
							? trim(p.substr(0, p.size() - 3)) : p;
					bool ok = !base.empty() &&
						(std::isalpha(static_cast<unsigned char>(base[0])) ||
						 base[0] == '_');
					for (size_t i = 1; ok && i < base.size(); ++i)
					{
						if (!std::isalnum(static_cast<unsigned char>(base[i])) &&
						    base[i] != '_')
							ok = false;
					}
					if (!ok)
					{
						throw std::runtime_error(
							"error C0105: Syntax error in #define");
					}
				}

				// Check for variadic and handle __VA_ARGS__
				if (!macro.parameters.empty() && macro.parameters.back().find("...") != std::string::npos)
				{
					macro.isVariadic = true;
				}
			}
		}
		else
		{
			macro.isFunctionLike = false;
			macro.isVariadic = false;
		}
		
		std::string replacement = match[4];
		if (!replacement.empty())
		{
			const int replacementColumn = static_cast<int>(match.position(4)) + 1;
			Lexer lexer(replacement, currentFile, messageLine(lineNum), replacementColumn);
			try
			{
				macro.replacementList = lexer.tokenize();
			}
			catch (const std::exception& e)
			{
				// REMEMBERED, NOT RAISED.  A body that does not tokenise is not an
				// error until something expands it: the established compiler ACCEPTS
				// `#define UNUSED (1.0<FF>)` with no use anywhere and refuses the
				// same body the moment it is used.  We tokenise the replacement
				// list eagerly, which reported it at the definition - so the
				// failure is carried on the macro and re-raised from substitute().
				macro.bodyFailedToTokenise = true;
				macro.bodyTokeniseError = e.what();
				macro.replacementList.clear();
			}
			// Remove any trailing EOF token
			if(!macro.replacementList.empty() && macro.replacementList.back().type == TokenType::END_OF_FILE)
			{
				macro.replacementList.pop_back();
			}
		}
		macros[macro.name] = macro;
	}
	else
	{
		throw std::runtime_error("Malformed #define directive: " + directive);
	}
}

void Preprocessor::processUndef(const std::string& directive)
{
	// Extract macro name
	std::smatch match;
	static const std::regex undefRegex(R"(#\s*undef\s+(\w+))");

	if (std::regex_search(directive, match, undefRegex))
	{
		std::string name = match[1];
		macros.erase(name);
	}
	else
	{
		throw std::runtime_error("Malformed #undef directive: " + directive);
	}
}

void Preprocessor::processIfdef(const std::string& directive, bool isIfndef)
{
	// Extract macro name
	std::smatch match;
	static const std::regex ifdefRegex(R"(#\s*if(?:n)?def\s+(\w+))");

	if (std::regex_search(directive, match, ifdefRegex))
	{
		ConditionalState state;
		state.hasElse = false;

		// Same rule as processIf: a group inside a skipped one is inert, and
		// everActive has to say so or its #elif and #else arms will be
		// evaluated.  Setting only `active` left everActive false, which is
		// exactly the door the review cell walked through.
		if (enclosingInactive(0))
		{
			state.active = false;
			state.everActive = true;
		}
		else
		{
			const bool defined = isDefinedMacro(macros, match[1]);
			state.active = isIfndef ? !defined : defined;
			state.everActive = state.active;
		}

		conditionalStack.push(state);
	}
	else
	{
		throw std::runtime_error("Malformed #ifdef/#ifndef directive: " + directive);
	}
}

// Is the group ENCLOSING the one we are dealing with inactive?  skipTop is 0
// when a new group is about to be pushed (the top of the stack IS the parent)
// and 1 when we are inside a group and looking past our own entry (#elif).
//
// ONE test, because the three directives that open or continue a group must
// agree.  They did not: processIf suppressed a skipped group correctly while
// processIfdef still took everActive from its own predicate and processElif
// evaluated before looking at the parent, so
//     #if 0 / #ifdef NEVER / #elif defined( / #endif / #endif
// reached the #elif expression and refused where the established compiler accepts
// (review, on the first review build - my own skip fix had covered one of the
// three doors).
bool Preprocessor::enclosingInactive(size_t skipTop) const
{
	std::stack<ConditionalState> temp = conditionalStack;
	for (size_t i = 0; i < skipTop; ++i)
	{
		if (temp.empty())
			return false;
		temp.pop();
	}
	return !temp.empty() && !temp.top().active;
}

void Preprocessor::processIf(const std::string& directive)
{
	// Extract expression after #if
	size_t ifPos = directive.find("if");
	if(ifPos == std::string::npos)
	{
		throw std::runtime_error("Malformed #if directive: " + directive);
	}

	std::string expr = directive.substr(ifPos + 2);
	expr = trim(expr);

	ConditionalState state;
	state.hasElse = false;

	// A GROUP THAT IS BEING SKIPPED HAS ITS CONDITION READ, NEVER EVALUATED.
	// This used to evaluate first and zero the result afterwards, which was
	// invisible while a malformed condition could not fail - and stopped being
	// invisible the moment `defined` started diagnosing one:
	//     #if 0
	//     #if defined(          the established compiler ACCEPTS the file
	//     #endif
	//     #endif
	// everActive is set so that no #elif or #else arm of the skipped group can
	// activate either, and so that processElif's own guard keeps it from
	// evaluating those arms' expressions.
	if (enclosingInactive(0))
	{
		state.active = false;
		state.everActive = true;
	}
	else
	{
		state.active = evaluateExpression(expr);
		state.everActive = state.active;
	}

	conditionalStack.push(state);
}

void Preprocessor::processElif(const std::string& directive)
{
	if(conditionalStack.empty())
	{
		throw std::runtime_error("Unexpected #elif without matching #if");
	}

	ConditionalState& state = conditionalStack.top();
	if(state.hasElse)
	{
		throw std::runtime_error("#elif after #else is not allowed");
	}

	// The parent is read BEFORE anything is evaluated, not after.  Evaluating
	// first and zeroing the result afterwards is only invisible while nothing
	// in an expression can fail.
	if (enclosingInactive(1))
	{
		state.active = false;
	}
	else if(!state.everActive) // Only evaluate if no previous branch was active
	{
		// Extract expression after #elif
		size_t elifPos = directive.find("elif");
		if (elifPos == std::string::npos)
		{
			throw std::runtime_error("Malformed #elif directive: " + directive);
		}

		std::string expr = directive.substr(elifPos + 4);
		expr = trim(expr);

		state.active = evaluateExpression(expr);

		if(state.active)
		{
			state.everActive = true;
		}
	}
	else
	{
		state.active = false; // Previous branch was active, so this one is not
	}
}

void Preprocessor::processElse()
{
	if(conditionalStack.empty())
	{
		throw std::runtime_error("Unexpected #else without matching #if");
	}

	ConditionalState& state = conditionalStack.top();
	if(state.hasElse)
	{
		throw std::runtime_error("Multiple #else directives in the same #if block are not allowed");
	}

	state.hasElse = true;

	if(!state.everActive) // Only active if no previous branch was active
	{
		state.active = true;
		// Check parent
		if (conditionalStack.size() > 1)
		{
			std::stack<ConditionalState> temp = conditionalStack;
			temp.pop();
			if (!temp.top().active)
			{
				state.active = false;
			}
		}
		state.everActive = state.active;
	}
	else
	{
		state.active = false; // Previous branch was active, so this one is not
	}
}

void Preprocessor::processEndif()
{
	if(conditionalStack.empty())
	{
		throw std::runtime_error("Unexpected #endif without matching #if");
	}
	conditionalStack.pop();
}

// TO DO:
void Preprocessor::processPragma(const std::string& directive, std::string& output)
{
	// Extract pragma content
	size_t pragmaPos = directive.find("pragma");
	if(pragmaPos == std::string::npos)
	{
		throw std::runtime_error("Malformed #pragma directive: " + directive);
	}

	std::string content = directive.substr(pragmaPos + 6);
	content = trim(content);
	std::string pragmaName = content.substr(0, content.find_first_of(" \t"));
	for (char& c : pragmaName)
		c = static_cast<char>(std::tolower(static_cast<unsigned char>(c)));

	// Handle specific pragmas
	if(content == "once")
	{
		// Mark current file as included to prevent future inclusions
		if(!currentProcessingFile.empty())
		{
			includeGuards.insert(currentProcessingFile);
		}
	}
	else if (pragmaName == "alphakill")
	{
		// #pragma alphakill <samplerName>
		// RSX Cg extension: tells the runtime to discard fragments
		// where the named sampler returns alpha == 0.  Container-only
		// recorded here so DCE preserves fetches and the .fpo emitter can
		// inject one synthetic $kill_NNNN CgBinaryParameter per sampler
		// in declaration order.
		std::string rest = trim(content.substr(9));
		// Strip a trailing semicolon if the user wrote one.
		if (!rest.empty() && rest.back() == ';') rest.pop_back();
		rest = trim(rest);
		if (!rest.empty() && alphakillSeen_.insert(rest).second)
			alphakillSamplers_.push_back(rest);
	}
	else if (content.find("warning") == 0)
	{
		// TO DO: Pass through for now, but could track warning state
		output += directive + "\n"; // Pass through
	}
	else if(content.find("pack_matrix") == 0)
	{
		// #pragma pack_matrix (row_major/column_major)
		// Pass through, affects parsing pahse
		output += directive + "\n"; // Pass through
	}
	else if (content.find("register_buffer") == 0 ||
		content.find("memory_buffer") == 0 ||
		content.find("readwrite_buffer") == 0 ||
		content.find("strip_buffer") == 0 ||
		content.find("enable_buffer_symbols") == 0 ||
		content.find("disable_buffer_symbols") == 0) {
		// PSVita uniform buffer pragmas
		output += directive + "\n"; // Pass through
	}
	else if (content.find("loop") == 0) {
		// #pragma loop (unroll: always/never/default)
		output += directive + "\n"; // Pass through
	}
	else if (content.find("branch") == 0) {
		// #pragma branch (flatten: always/never/default)
		output += directive + "\n"; // Pass through
	}
	else if (content.find("argument") == 0) {
		// #pragma argument (O0-O4, fastmath, etc.)
		output += directive + "\n"; // Pass through
	}
	else if (content.find("position_invariant") == 0) {
		// #pragma position_invariant <func>
		output += directive + "\n"; // Pass through
	}
	else if (content.find("disable_bank_clash_adjustment") == 0) {
		// PSVita specific optimization pragma
		output += directive + "\n"; // Pass through
	}
	else if (pragmaName == "texformat")
	{
		// #pragma texformat <sampler> <format>
		// The established compiler accepts it; this compiler does not
		// implement it.  Diagnose instead of ignoring silently, then pass
		// the directive through so the emitted container is unchanged.
		std::cerr << (currentProcessingFile.empty() ? "<input>"
			: currentProcessingFile)
			<< ": warning: #pragma texformat is not supported and has no effect"
			<< std::endl;
		output += directive + "\n"; // Pass through
	}
	else
	{
		// Unknown pragmas are ignored or can be passed through
		output += directive + "\n"; // Pass through unknown pragmas
	}
}

// Handle backslash-newline continuation (line splicing)
// This is Phase 1 of preprocessing per the C standard
// Lines ending with '\' followed by newline are joined together
std::string Preprocessor::spliceLines(const std::string& src,
                                      std::vector<int>* physicalLinesPerSpliced)
{
	std::string result;
	result.reserve(src.size());
	// How many source lines the spliced line being built has eaten so far.
	// A continuation removes a newline the author wrote; counting them here
	// is what lets a diagnostic below a multi-line #define still name the
	// author's line.
	int physicalForCurrent = 1;

	size_t i = 0;
	while (i < src.size())
	{
		char c = src[i];

		// Check for backslash followed by newline (line continuation)
		if (c == '\\')
		{
			// Look ahead for newline (handle both \n and \r\n)
			size_t next = i + 1;

			// Skip any trailing whitespace between \ and newline (non-standard but common)
			while (next < src.size() && (src[next] == ' ' || src[next] == '\t'))
			{
				next++;
			}

			if (next < src.size())
			{
				if (src[next] == '\n')
				{
					// Backslash-newline: skip both, continue on next line
					i = next + 1;
					physicalForCurrent++;
					continue;
				}
				else if (src[next] == '\r' && next + 1 < src.size() && src[next + 1] == '\n')
				{
					// Backslash-CRLF: skip all three characters
					i = next + 2;
					physicalForCurrent++;
					continue;
				}
			}

			// Not a line continuation, just a regular backslash
			result.push_back(c);
			i++;
		}
		else
		{
			result.push_back(c);
			if (c == '\n')
			{
				if (physicalLinesPerSpliced)
					physicalLinesPerSpliced->push_back(physicalForCurrent);
				physicalForCurrent = 1;
			}
			i++;
		}
	}

	return result;
}

// Whether the line that starts at LINESTART is a #define so far.
static bool isDefineLine(const std::string& text, size_t lineStart)
{
	const auto skipSpaces = [&](size_t at) {
		at = text.find_first_not_of(" \t\r", at);
		return at == std::string::npos ? text.size() : at;
	};
	const std::string word = "define";
	size_t at = skipSpaces(lineStart);
	if (at == text.size() || text[at] != '#') return false;
	at = skipSpaces(at + 1);
	if (text.compare(at, word.size(), word) != 0) return false;
	at += word.size();
	return at == text.size() || !(std::isalnum(static_cast<unsigned char>(text[at])) || text[at] == '_');
}

// Remove // and /* */ comments while preserving newlines (for line numbers).
// A comment that starts in a #define does not end it at a line break: the
// lines become one, and PHYSICALLINES, the source lines of each line, says so.
// Every other directive ends with its line (measured).
std::string Preprocessor::stripCommentsPreserveNewlines(const std::string& src, std::vector<int>& physicalLines)
{
	std::string out;
	out.reserve(src.size());
	size_t lineIndex = 0;
	size_t lineStart = 0;
	const auto newline = [&] {
		out.push_back('\n');
		++lineIndex;
		lineStart = out.size();
	};

	bool inString = false;
	char stringQuote = '\0';
	bool escaped = false;
	size_t i = 0;
	while (i < src.size())
	{
		char c = src[i];
		char n = (i + 1 < src.size()) ? src[i + 1] : '\0';

		// A string ends with its line at the latest: `#error don't`.
		if (inString && c != '\n')
		{
			out.push_back(c);
			if (escaped) { escaped = false; }
			else if (c == '\\') { escaped = true; }
			else if (c == stringQuote) { inString = false; stringQuote = '\0'; }
			i++;
			continue;
		}
		inString = false;

		// Enter string
		if (c == '"' || c == '\'')
		{
			inString = true; stringQuote = c; escaped = false;
			out.push_back(c);
			i++;
			continue;
		}

		// Line comment
		if (c == '/' && n == '/')
		{
			// Consume until newline; keep newline(s)
			i += 2;
			while (i < src.size() && src[i] != '\n') i++;
			// Newline (if any) will be processed normally below
			continue;
		}

		// Block comment
		if (c == '/' && n == '*')
		{
			const bool inDefine = isDefineLine(out, lineStart);
			i += 2;
			while (i < src.size())
			{
				if (src[i] == '\n')
				{
					if (!inDefine)
						newline();
					else if (lineIndex + 1 < physicalLines.size())
					{
						physicalLines[lineIndex] += physicalLines[lineIndex + 1];
						physicalLines.erase(physicalLines.begin() + static_cast<std::ptrdiff_t>(lineIndex) + 1);
					}
					i++;
					continue;
				}
				if (src[i] == '*' && (i + 1 < src.size()) && src[i + 1] == '/')
				{
					i += 2;
					break;
				}
				i++;
			}
			// A comment stands for a space: float4/**/main is two words.
			out.push_back(' ');
			continue;
		}

		// Normal char
		if (c == '\n') newline();
		else out.push_back(c);
		i++;
	}
	return out;
}

// Expand macros in code regions, while preserving comments verbatim
std::string Preprocessor::expandWithCommentsAware(
	const std::string& line,
	bool& inBlockComment,
	const std::string& currentFile,
	int lineNum)
{
	// Fast path: if no comment markers and not inside block comment
	if (!inBlockComment && line.find('/') == std::string::npos)
	{
		return expandMacros(line, currentFile, lineNum);
	}

	std::string result;
	result.reserve(line.size());

	bool inString = false;
	char stringQuote = '\0';
	bool escaped = false;

	size_t i = 0;
	size_t segStart = 0; // start of code segment to expand

	auto flushCodeSegment = [&](size_t endExclusive) {
		if (endExclusive > segStart)
		{
			std::string code = line.substr(segStart, endExclusive - segStart);
			result += expandMacros(code, currentFile, lineNum, static_cast<int>(segStart) + 1);
		}
		segStart = endExclusive;
	};

	while (i < line.size())
	{
		char c = line[i];
		char n = (i + 1 < line.size()) ? line[i + 1] : '\0';

		if (inBlockComment)
		{
			// Emit comment chars as-is
			result.push_back(c);
			if (c == '*' && n == '/')
			{
				result.push_back(n);
				i += 2;
				inBlockComment = false;
				segStart = i;
				continue;
			}
			i++;
			continue;
		}

		if (inString)
		{
			if (escaped) { escaped = false; }
			else if (c == '\\') { escaped = true; }
			else if (c == stringQuote) { inString = false; stringQuote = '\0'; }
			i++;
			continue;
		}

		// Enter string literal
		if (c == '"' || c == '\'')
		{
			inString = true; stringQuote = c; escaped = false;
			i++;
			continue;
		}

		// Line comment start
		if (c == '/' && n == '/')
		{
			// Flush code before the comment, then append comment verbatim and finish line
			flushCodeSegment(i);
			result.append(line.begin() + i, line.end());
			return result;
		}

		// Block comment start
		if (c == '/' && n == '*')
		{
			// Flush code before the block comment, append '/*', then emit rest as comment until closing
			flushCodeSegment(i);
			result.push_back('/'); result.push_back('*');
			i += 2;
			inBlockComment = true;
			continue;
		}

		i++;
	}

	// Flush trailing code (if any)
	flushCodeSegment(i);
	return result;
}

// Helper to determine if a space is needed before a token
static bool needsSpaceBefore(TokenType prevType, TokenType currType)
{
	// Don't add space at the very beginning
	if (prevType == TokenType::END_OF_FILE) return false;

	// Punctuation that doesn't want space before
	switch (currType)
	{
	case TokenType::COMMA:
	case TokenType::SEMICOLON:
	case TokenType::RPAREN:
	case TokenType::RBRACKET:
	case TokenType::RBRACE:
	case TokenType::DOT:
		return false;
	default:
		break;
	}

	// Punctuation that doesn't want space after
	switch (prevType)
	{
	case TokenType::LPAREN:
	case TokenType::LBRACKET:
	case TokenType::LBRACE:
	case TokenType::DOT:
		return false;
	default:
		break;
	}

	// NUMBER followed by IDENTIFIER or vice versa should not have space
	// This handles cases like "2D" in sampler2D or "float4"
	if ((prevType == TokenType::NUMBER && currType == TokenType::IDENTIFIER) ||
		(prevType == TokenType::IDENTIFIER && currType == TokenType::NUMBER))
	{
		return false;
	}

	// Most other tokens need space between them
	return true;
}

// Expand macros in one line of text.
//
// This is the standard hide-set algorithm (Prosser): every token carries the
// set of macro names that must NOT be expanded at it.  A macro's replacement
// inherits the invoking token's hide set plus the macro's own name, so a
// macro that names itself - `#define dot(x,y) saturate(dot(x,y))`, the
// "NVIDIA fix" idiom in the libretro corpus - expands exactly once, and a
// mutual cycle (`#define A B` / `#define B A`) stops when the name comes
// round again.  The text-based fixpoint loop this replaced re-tokenised the
// whole line after every substitution and so could not remember what had
// already been expanded: on either shape it never terminated (recursive-macro-termination).
// The established compiler accepts both shapes; a preprocessor that spins cannot be
// worked around at all.
namespace {

struct HsToken
{
	Token tok;
	std::set<std::string> hs;
};

using HsTokens = std::vector<HsToken>;

// Re-lex a spelling produced by token pasting into tokens carrying `hs`.
void lexInto(const std::string& text, const std::set<std::string>& hs, HsTokens& out)
{
	Lexer partLexer(text);
	for (const Token& t : partLexer.tokenize())
	{
		if (t.type != TokenType::END_OF_FILE)
			out.push_back({ t, hs });
	}
}

// The tokens of an #if as text.  Only letters that touched the number before
// them stay there (1L): `0 x10` is not a hex number.
std::string spellCondition(const HsTokens& toks)
{
	std::string text;
	for (const HsToken& t : toks)
	{
		if (!t.tok.afterNumber && !text.empty())
			text += ' ';
		text += t.tok.lexeme;
	}
	return text;
}

std::string spell(const HsTokens& toks)
{
	std::string text;
	TokenType prev = TokenType::END_OF_FILE;
	for (const HsToken& t : toks)
	{
		if (needsSpaceBefore(prev, t.tok.type) && !text.empty())
			text += ' ';
		text += t.tok.lexeme;
		prev = t.tok.type;
	}
	return text;
}

class HideSetExpander
{
public:
	// `onDateTime` runs before the driver's __DATE__ or __TIME__ binding is
	// substituted, so the value is computed only when it is really expanded.
	HideSetExpander(const std::unordered_map<std::string, MacroDefinition>& macros,
	                std::function<void()> onDateTime)
		: macros_(macros), onDateTime_(std::move(onDateTime)) {}

	// `conditional`: #if / #elif expression text.  See takeDefinedOperand.
	HsTokens expand(std::deque<HsToken> in, bool conditional = false)
	{
		HsTokens out;
		while (!in.empty())
		{
			HsToken t = std::move(in.front());
			in.pop_front();
			// THE `defined` OPERATOR IS RECOGNISED HERE, INSIDE THE EXPANSION,
			// and before both the hide-set test and the macro lookup.
			//
			// Not before expansion and not after it.  Before is not enough:
			//     #define D defined
			//     #if D(X)                       reference TRUE
			// only produces the operator once D has been replaced.  After is
			// worse: this expander pushes a replacement onto the FRONT of the
			// queue and rescans it, so by the time any later pass could look,
			// D(X) has already become defined(1) and the operand name is gone.
			// Sitting in the loop is the only place that sees the operator the
			// moment it appears with its operand still unexpanded behind it.
			//
			// Before macros_.find, because the operator outranks a macro of
			// the same name:
			//     #define defined 9
			//     #if defined(X)                 reference FALSE, not 9(X)
			if (conditional && t.tok.type == TokenType::IDENTIFIER &&
			    t.tok.lexeme == "defined")
			{
				out.push_back(takeDefinedOperand(in, t));
				continue;
			}
			if (t.tok.type != TokenType::IDENTIFIER || t.hs.count(t.tok.lexeme))
			{
				out.push_back(std::move(t));
				continue;
			}
			auto it = macros_.find(t.tok.lexeme);
			if (it == macros_.end())
			{
				out.push_back(std::move(t));
				continue;
			}
			const MacroDefinition& macro = it->second;

			if (!macro.isFunctionLike)
			{
				// A dry scan never reaches the output, so a date inside an
				// argument the callee drops is never read: DROP(__DATE__)
				// compiles with an invalid SOURCE_DATE_EPOCH.
				if (!macro.countsAsDefined && dryScanDepth_ == 0 &&
				    (macro.name == "__DATE__" || macro.name == "__TIME__"))
					onDateTime_();
				std::set<std::string> hs = t.hs;
				hs.insert(macro.name);
				HsTokens rep = substitute(macro, {}, {}, hs);
				in.insert(in.begin(), rep.begin(), rep.end());
				continue;
			}

			// Function-like: only an invocation - the name followed by '(' -
			// expands; a bare name is an ordinary identifier.
			if (in.empty() || in.front().tok.type != TokenType::LPAREN)
			{
				out.push_back(std::move(t));
				continue;
			}
			in.pop_front(); // '('
			std::vector<HsTokens> args;
			HsTokens cur;
			int depth = 1;
			std::set<std::string> rparenHs;
			while (!in.empty())
			{
				HsToken a = std::move(in.front());
				in.pop_front();
				if (a.tok.type == TokenType::LPAREN)
				{
					depth++;
				}
				else if (a.tok.type == TokenType::RPAREN)
				{
					depth--;
					if (depth == 0)
					{
						rparenHs = a.hs;
						break;
					}
				}
				else if (a.tok.type == TokenType::COMMA && depth == 1)
				{
					args.push_back(std::move(cur));
					cur.clear();
					continue;
				}
				cur.push_back(std::move(a));
			}
			if (!cur.empty())
				args.push_back(std::move(cur));

			if ((!macro.isVariadic && args.size() != macro.parameters.size()) ||
				(macro.isVariadic && args.size() < (macro.parameters.empty() ? 0 : macro.parameters.size() - 1)))
			{
				throw std::runtime_error("Macro " + macro.name + " called with incorrect number of arguments");
			}

			// Arguments are fully expanded before substitution (except where
			// they meet ##, which pastes their raw spelling) - BUT ONLY THE
			// ONES THE REPLACEMENT LIST ACTUALLY NAMES.  An argument bound to
			// a parameter the body never mentions is not expanded at all, so
			// nothing in it reaches the token stream:
			//     #define BAD  (1.0<FF>)
			//     #define DROP(x) 2.0
			//     DROP(BAD)          established ACCEPTS
			// Expanding every argument regardless made that refuse, because
			// BAD's body does not tokenise (found in review). Skipping the
			// unused ones is also just what the language says.
			// WHICH PARAMETERS NEED THE EXPANDED ARGUMENT - decided PER
			// OCCURRENCE, not per parameter.  An occurrence that is an operand
			// of ## takes the RAW spelling (substitute() already does that);
			// only an occurrence it resolves through expandedArgs needs the
			// argument expanded at all.
			//
			// Marking a parameter "used" because its name appears ANYWHERE was
			// wrong and measurable: with BAD holding a form feed,
			//     #define CAT(a,b) a##b      CAT(BAD,x)
			// pastes BAD raw and the established compiler ACCEPTS, but pre-expanding the
			// argument refused it (review, confirmed on two independent builds;
			// A reviewer measured the established compiler verdicts m19/m20). The mixed shape
			//     #define BOTH(a,b) a##b + a    BOTH(BAD,x)
			// is reference REFUSE, because the plain occurrence of `a` DOES
			// expand - which is exactly why the decision cannot be per
			// parameter in either direction.
			//
			// This walk mirrors substitute()'s: the ## right-hand run is
			// consumed the same way, and a parameter immediately before ## is
			// its left operand.
			std::set<std::string> usedParams;
			// Every identifier the replacement list spells, whatever its role.
			std::set<std::string> mentionedParams;
			for (const Token& rt : macro.replacementList)
				if (rt.type == TokenType::IDENTIFIER)
					mentionedParams.insert(rt.lexeme);
			{
				const std::vector<Token>& rl = macro.replacementList;
				for (size_t ri = 0; ri < rl.size(); ++ri)
				{
					if (rl[ri].type == TokenType::OP_HASH_HASH)
					{
						size_t la = ri + 1;
						TokenType prevKind = TokenType::END_OF_FILE;
						bool first = true;
						while (la < rl.size() &&
						       (rl[la].type == TokenType::NUMBER ||
						        rl[la].type == TokenType::IDENTIFIER) &&
						       (first || rl[la].type != prevKind))
						{
							prevKind = rl[la].type;
							first = false;
							++la;   // pasted: raw, so no expansion needed
						}
						ri = la - 1;
						continue;
					}
					if (rl[ri].type != TokenType::IDENTIFIER) continue;
					// The left operand of ## is raw too.
					if (ri + 1 < rl.size() &&
					    rl[ri + 1].type == TokenType::OP_HASH_HASH) continue;
					usedParams.insert(rl[ri].lexeme);
				}
			}
			std::vector<HsTokens> expandedArgs;
			expandedArgs.reserve(args.size());
			for (size_t ai = 0; ai < args.size(); ++ai)
			{
				const bool named =
					ai < macro.parameters.size()
						? usedParams.count(macro.parameters[ai]) != 0
						: usedParams.count("__VA_ARGS__") != 0;
				if (named)
				{
					// EXPLICITLY NOT conditional.  A macro argument is
					// pre-expanded like any other text, and the established compiler
					// refuses what that produces rather than protecting it:
					//     #define X 1
					//     #define HAS(x) defined(x)
					//     #if HAS(X)            C0105 - the argument became 1
					//     #define ID(x) x
					//     #if ID(defined(X))    C0105 - the same, from inside
					// Inheriting the mode here would wrong-ACCEPT both and
					// look like a fix (review; cells f5 and g1).
					expandedArgs.push_back(
						expand(std::deque<HsToken>(args[ai].begin(), args[ai].end()), false));
				}
				else
				{
					// Never substituted through expandedArgs, so its expansion
					// is never OUTPUT.  The raw spelling is kept so ## and #
					// still see what was written.
					//
					// But an argument whose parameter the body does not mention
					// AT ALL is still SCANNED: the established compiler checks the macro
					// calls inside it (the established compiler, C0107):
					//     #define ONE(x) x      #define DROP(x) 1.0
					//     DROP(ONE(1,2))          established REFUSES
					//     DROP(DROP(ONE(1,2)))    established REFUSES
					// while a body that does not tokenise is still only raised
					// where it reaches the token stream, which a dry scan never
					// does:
					//     DROP(BAD)  DROP(KEEP(BAD))   established ACCEPTS
					// An argument used only as a # or ## operand is NOT scanned:
					// CAT(ONE(1,2),1) and STR(ONE(1,2)) fail on the established compiler for
					// the paste / the cast, never for ONE's arity.
					const bool mentioned =
						ai < macro.parameters.size()
							? mentionedParams.count(macro.parameters[ai]) != 0
							: mentionedParams.count("__VA_ARGS__") != 0;
					if (!mentioned)
					{
						++dryScanDepth_;
						try
						{
							(void)expand(std::deque<HsToken>(args[ai].begin(), args[ai].end()), false);
						}
						catch (...)
						{
							--dryScanDepth_;
							throw;
						}
						--dryScanDepth_;
					}
					expandedArgs.push_back(args[ai]);
				}
			}

			std::set<std::string> hs;
			std::set_intersection(t.hs.begin(), t.hs.end(), rparenHs.begin(), rparenHs.end(),
			                      std::inserter(hs, hs.begin()));
			hs.insert(macro.name);
			HsTokens rep = substitute(macro, args, expandedArgs, hs);
			in.insert(in.begin(), rep.begin(), rep.end());
		}
		return out;
	}

private:
	const std::unordered_map<std::string, MacroDefinition>& macros_;
	std::function<void()> onDateTime_;
	// > 0 while scanning an argument whose expansion is discarded; see the
	// argument loop in expand().
	mutable int dryScanDepth_ = 0;

	// Consume `( IDENT )` or a bare `IDENT` from the front of `in` WITHOUT
	// expanding it, and answer 1 or 0.  The operand is the name as written:
	//     #define X 1
	//     #define A X
	//     #if defined(A)        TRUE - A is a macro; what it expands to is
	//                           never asked, and 1 is not a macro name.
	// Anything that is not one of the two forms is an error in the directive,
	// which is how the established compiler reads `defined(`, `defined()` and
	// `defined(1)`.  A form that merely LOOKS well formed is not enough: the
	// old regex pair matched only the good shapes and left the bad ones to the
	// expression parser, which evaluated them happily.
	HsToken takeDefinedOperand(std::deque<HsToken>& in, const HsToken& op) const
	{
		auto bad = []() {
			throw std::runtime_error("error C0105: Syntax error in #if");
		};
		bool parenthesised = false;
		if (!in.empty() && in.front().tok.type == TokenType::LPAREN)
		{
			parenthesised = true;
			in.pop_front();
		}
		if (in.empty() || in.front().tok.type != TokenType::IDENTIFIER)
			bad();
		const std::string name = in.front().tok.lexeme;
		in.pop_front();
		if (parenthesised)
		{
			if (in.empty() || in.front().tok.type != TokenType::RPAREN)
				bad();
			in.pop_front();
		}
		// isDefinedMacro is the SAME predicate #ifdef uses, so the two
		// spellings cannot drift apart.  defined(defined) is false because
		// `defined` is not a macro; defined(__LINE__) is false because the
		// binding the driver owns says so even though __LINE__ expands - and
		// it becomes TRUE the moment the source writes its own #define.
		HsToken answer = op;
		answer.tok.type = TokenType::NUMBER;
		answer.tok.lexeme = isDefinedMacro(macros_, name) ? "1" : "0";
		answer.hs.clear();
		return answer;
	}

	// The argument bound to `name`, raw or expanded; a variadic tail is the
	// remaining arguments joined with commas.  Returns false for a
	// non-parameter identifier.
	bool argFor(const MacroDefinition& macro, const std::vector<HsTokens>& args,
	            const std::string& name, HsTokens& out) const
	{
		for (size_t p = 0; p < macro.parameters.size(); ++p)
		{
			if (macro.parameters[p] != name)
				continue;
			out.clear();
			if (macro.isVariadic && p == macro.parameters.size() - 1)
			{
				for (size_t v = p; v < args.size(); ++v)
				{
					if (v > p)
						out.push_back({ Token{ TokenType::COMMA, ",", 0, 0, "" }, {} });
					out.insert(out.end(), args[v].begin(), args[v].end());
				}
			}
			else if (p < args.size())
			{
				out = args[p];
			}
			return true;
		}
		return false;
	}

	HsTokens substitute(const MacroDefinition& macro, const std::vector<HsTokens>& rawArgs,
	                    const std::vector<HsTokens>& expandedArgs, const std::set<std::string>& hs) const
	{
		// THE DEFERRED BODY FAILURE, RAISED HERE AND NOWHERE ELSE.  This is the
		// one place a replacement list actually becomes output, so it is the
		// only place the body reaches the token stream.  Raising it where the
		// NAME was looked up instead refused two shapes the established compiler accepts,
		// found independently by two reviewers within a minute of each other:
		//   a FUNCTION-LIKE name not followed by "(" is not a use at all
		//     #define F(x) ((x)<FF>*2.0)   then   float F = t.x;
		//   and an argument the callee never substitutes is never expanded
		//     #define DROP(x) 1.0          then   DROP(BAD)
		// Both accept on the established compiler and on the parent.
		// A DRY SCAN of an argument no parameter names never produces output,
		// so it never reaches the token stream either (DROP(BAD) accepts).
		if (macro.bodyFailedToTokenise && dryScanDepth_ == 0)
		{
			throw std::runtime_error(macro.bodyTokeniseError);
		}
		const std::vector<Token>& rl = macro.replacementList;
		HsTokens out;
		for (size_t ri = 0; ri < rl.size(); ++ri)
		{
			const Token& rt = rl[ri];
			if (rt.type == TokenType::OP_HASH_HASH)
			{
				// Token pasting: the spelling before ## joined to the spelling
				// after it, then re-lexed.  A run of adjacent NUMBER/IDENTIFIER
				// tokens of alternating kind after ## is one spelling ("2D"
				// lexes as NUMBER 2 + IDENTIFIER D), as before this rewrite.
				std::string left;
				if (!out.empty())
				{
					left = out.back().tok.lexeme;
					out.pop_back();
				}
				std::string right;
				size_t la = ri + 1;
				TokenType prevKind = TokenType::END_OF_FILE;
				while (la < rl.size() &&
				       (rl[la].type == TokenType::NUMBER || rl[la].type == TokenType::IDENTIFIER) &&
				       (right.empty() || rl[la].type != prevKind))
				{
					HsTokens raw;
					if (rl[la].type == TokenType::IDENTIFIER && argFor(macro, rawArgs, rl[la].lexeme, raw))
						right += spell(raw);
					else
						right += rl[la].lexeme;
					prevKind = rl[la].type;
					la++;
				}
				lexInto(left + right, hs, out);
				ri = la - 1;
				continue;
			}
			HsTokens arg;
			if (rt.type == TokenType::IDENTIFIER && argFor(macro, expandedArgs, rt.lexeme, arg))
			{
				// A parameter that is itself the left operand of ## pastes raw.
				if (ri + 1 < rl.size() && rl[ri + 1].type == TokenType::OP_HASH_HASH)
					argFor(macro, rawArgs, rt.lexeme, arg);
				for (HsToken a : arg)
				{
					a.hs.insert(hs.begin(), hs.end());
					out.push_back(std::move(a));
				}
				continue;
			}
			out.push_back({ rt, hs });
		}
		return out;
	}
};

} // namespace

std::string Preprocessor::expandMacros(
	const std::string& text,
	const std::string& currentFile,
	int lineNum,
	int startColumn,
	bool conditional)
{
	Lexer lexer(text, currentFile, messageLine(lineNum), startColumn);
	std::deque<HsToken> in;
	bool anyMacroName = false;
	for (const Token& t : lexer.tokenize())
	{
		if (t.type == TokenType::END_OF_FILE)
			continue;
		if (t.type == TokenType::IDENTIFIER && macros.find(t.lexeme) != macros.end())
			anyMacroName = true;
		in.push_back({ t, {} });
	}
	// No macro name on the line: keep the original spacing and text.
	// NOT in conditional mode, where the work is the `defined` operator rather
	// than any macro.  `#if defined(NEVER)`, `#if defined(__LINE__)` and every
	// malformed `defined(` line contain no macro name at all, so this return
	// would hand them straight to the expression parser and the operator would
	// never be seen.
	if (!anyMacroName && !conditional)
		return text;
	HideSetExpander expander(macros, [this] { ensureDateAndTimeMacros(); });
	const HsTokens expanded = expander.expand(std::move(in), conditional);
	return conditional ? spellCondition(expanded) : spell(expanded);
}

// Evaluates the expression of an #if or #elif.  Every value is a signed 32-bit
// int that wraps; the suffix u changes nothing and a shift count is taken
// modulo 32 (measured).  ?: and the suffix L are extensions, the established
// compiler refuses them.  A division by 0 is an error only where its value is
// used: `defined(N) && 4 / N` is fine.
namespace {

struct ExprParser
{
	const std::string& src;
	size_t pos = 0;
	int unused = 0;   // > 0 inside an operand whose value is not used

	explicit ExprParser(const std::string& s) : src(s) {}

	[[noreturn]] static void fail(const std::string& message)
	{
		throw std::runtime_error("error " + message);
	}
	[[noreturn]] static void syntaxError() { fail("C0105: Syntax error in #if"); }

	// Something else stands where the expression should end or go on.  A
	// malformed number there is reported as such.
	[[noreturn]] void unexpected()
	{
		skipWhitespace();
		if (std::isdigit(static_cast<unsigned char>(at()))) parseNumber();
		syntaxError();
	}

	// ++ and -- are tokens of their own; two signs have a space between them.
	void refuseIncrement() const
	{
		if ((at() == '+' || at() == '-') && at(1) == at()) syntaxError();
	}

	char at(size_t offset = 0) const { return pos + offset < src.size() ? src[pos + offset] : '\0'; }
	static bool isWord(char c) { return std::isalnum(static_cast<unsigned char>(c)) || c == '_'; }

	void skipWhitespace()
	{
		while (pos < src.size() && std::isspace(static_cast<unsigned char>(src[pos])))
			++pos;
	}

	bool match(char c)
	{
		skipWhitespace();
		if (at() != c) return false;
		++pos;
		return true;
	}

	int32_t parseNumber()
	{
		const bool hex = at() == '0' && (at(1) == 'x' || at(1) == 'X');
		const bool octal = !hex && at() == '0';
		const auto isDigit = [&](char c) {
			return (hex ? std::isxdigit(static_cast<unsigned char>(c)) : std::isdigit(static_cast<unsigned char>(c))) != 0;
		};
		if (hex)
		{
			pos += 2;
			if (!isDigit(at())) fail("C0127: error in hex constant");
		}
		uint64_t value = 0;
		for (; isDigit(at()); ++pos)
		{
			const char c = at();
			if (octal && c > '7') fail(std::string("C0128: invalid digit '") + c + "' in octal constant");
			const int digit = std::isdigit(static_cast<unsigned char>(c)) ? c - '0' : (c | 32) - 'a' + 10;
			value = value * (hex ? 16 : octal ? 8 : 10) + static_cast<uint64_t>(digit);
			if (value > 0xFFFFFFFFULL)
				fail(hex ? "C0126: hex constant overflow" : "C0125: integer constant overflow");
		}
		while (at() == 'u' || at() == 'U' || at() == 'l' || at() == 'L')
			++pos;
		if (hex && isWord(at()))
			fail(std::string("C0129: invalid char '") + at() + "' in integer constant suffix");
		if (isWord(at()) || at() == '.') syntaxError();
		return static_cast<int32_t>(static_cast<uint32_t>(value));
	}

	int32_t parseUnary()
	{
		skipWhitespace();
		refuseIncrement();
		const char c = at();
		if (c == '!') { ++pos; return parseUnary() == 0; }
		if (c == '~') { ++pos; return ~parseUnary(); }
		if (c == '+') { ++pos; return parseUnary(); }
		if (c == '-') { ++pos; return wrap(-static_cast<int64_t>(parseUnary())); }
		if (c == '(')
		{
			++pos;
			const int32_t value = parseTernary();
			if (!match(')')) unexpected();
			return value;
		}
		if (std::isdigit(static_cast<unsigned char>(c))) return parseNumber();
		if (!isWord(c)) syntaxError();
		// A name that is not a macro is 0.
		while (isWord(at())) ++pos;
		return 0;
	}

	static int32_t wrap(int64_t value) { return static_cast<int32_t>(static_cast<uint32_t>(value)); }

	struct Operator { const char* text; int precedence; };

	// The binary operator at the current position; the longer spellings first.
	const Operator* peekOperator()
	{
		static const Operator operators[] = {
			{"||", 1}, {"&&", 2}, {"==", 6}, {"!=", 6}, {"<<", 8}, {">>", 8}, {"<=", 7}, {">=", 7},
			{"|", 3}, {"^", 4}, {"&", 5}, {"<", 7}, {">", 7}, {"+", 9}, {"-", 9}, {"*", 10}, {"/", 10}, {"%", 10}};
		skipWhitespace();
		refuseIncrement();
		for (const Operator& op : operators)
			if (src.compare(pos, std::strlen(op.text), op.text) == 0)
				return &op;
		return nullptr;
	}

	int32_t apply(const std::string& op, int32_t left, int32_t right) const
	{
		const int64_t l = left, r = right;
		if (op == "||") return l || r;
		if (op == "&&") return l && r;
		if (op == "==") return l == r;
		if (op == "!=") return l != r;
		if (op == "<=") return l <= r;
		if (op == ">=") return l >= r;
		if (op == "<") return l < r;
		if (op == ">") return l > r;
		if (op == "<<") return wrap(l * (int64_t(1) << (r & 31)));
		if (op == ">>") return wrap(l >> (r & 31));
		if (op == "|") return left | right;
		if (op == "^") return left ^ right;
		if (op == "&") return left & right;
		if (op == "+") return wrap(l + r);
		if (op == "-") return wrap(l - r);
		if (op == "*") return wrap(l * r);
		if (r == 0)
		{
			if (unused == 0) fail("division by 0 in #if");
			return 0;
		}
		return wrap(op == "/" ? l / r : l % r);
	}

	int32_t parseBinary(int lowest)
	{
		int32_t left = parseUnary();
		for (const Operator* op = peekOperator(); op && op->precedence >= lowest; op = peekOperator())
		{
			const std::string text = op->text;
			pos += text.size();
			const bool skips = (text == "&&" && left == 0) || (text == "||" && left != 0);
			unused += skips;
			const int32_t right = parseBinary(op->precedence + 1);
			unused -= skips;
			left = apply(text, left, right);
		}
		return left;
	}

	int32_t parseTernary()
	{
		const int32_t condition = parseBinary(1);
		if (!match('?')) return condition;
		unused += condition == 0;
		const int32_t whenTrue = parseTernary();
		unused -= condition == 0;
		if (!match(':')) unexpected();
		unused += condition != 0;
		const int32_t whenFalse = parseTernary();
		unused -= condition != 0;
		return condition ? whenTrue : whenFalse;
	}

	int32_t evaluate()
	{
		const int32_t value = parseTernary();
		skipWhitespace();
		if (pos != src.size()) unexpected();
		return value;
	}
};

} // anonymous namespace

bool Preprocessor::evaluateExpression(const std::string& expr)
{
	// `defined` is resolved INSIDE this expansion, not before or after it -
	// see HideSetExpander::expand.  The two regexes that used to sit here ran
	// AFTER expandMacros, so the operand they captured was the EXPANDED token:
	// `#define X 1` turned defined(X) into defined(1), the lookup of "1"
	// failed, and the answer was 0.  The operator was therefore INVERTED for
	// every object-like macro - it reported false exactly when the macro was
	// defined, silently, on the branch, with no diagnostic.  The one shape it
	// got right was a FUNCTION-LIKE macro, whose name survives `defined(F)`
	// untouched because the "(" belongs to the operator (preprocessor-defined-operator).
	std::string processedExpr = trim(expandMacros(expr, "<expr>", 1, 1, true));

	// An empty condition is an error in the directive, not false:
	//     #define P
	//     #if P                 reference C0105
	if (processedExpr.empty())
		throw std::runtime_error("error C0105: Syntax error in #if");

	return ExprParser(processedExpr).evaluate() != 0;
}

std::string Preprocessor::findIncludeFile(const std::string& filename, bool isSystem, const std::string& currentFile)
{
	std::vector<std::string> searchPaths;

	if (!isSystem)
	{
		// First search relative to the current file
		const auto currentPath = rsx_cg::nativePath(currentFile);
		searchPaths.push_back(rsx_cg::nativeName(currentPath.parent_path()));
	}

	// Add include paths
	for (const auto& path : includePaths)
	{
		searchPaths.push_back(path);
	}

	// Search for the file
	for (const auto& path : searchPaths)
	{
		const auto fullPath = rsx_cg::nativePath(path) / rsx_cg::nativePath(filename);
		if (std::filesystem::exists(fullPath))
		{
			return rsx_cg::nativeName(fullPath);
		}
	}

	return "";
}

std::string Preprocessor::readFile(const std::string& filepath)
{
	const auto closeFile = [](std::FILE* f) { std::fclose(f); };
	std::unique_ptr<std::FILE, decltype(closeFile)> file(std::fopen(filepath.c_str(), "rb"), closeFile);
	if (!file)
	{
		throw std::runtime_error("Failed to open file: " + filepath);
	}

	// An empty header reaches EOF on the first read. Check for a read error
	// separately, including an error after a successful partial read.
	std::string text;
	char buffer[8192];
	while (const auto n = std::fread(buffer, 1, sizeof buffer, file.get()))
		text.append(buffer, n);
	if (std::ferror(file.get()))
		throw std::runtime_error("Failed to read include file: " + filepath);

	// Even a header with no tokens goes through the hook for dependency
	// tracking. The hook may itself consume the whole file (a lone BOM).
	if (sourceTextHook_)
	{
		sourceTextHook_(text, filepath);
	}
	return text;
}

std::string Preprocessor::trim(const std::string& str)
{
	size_t first = str.find_first_not_of(" \t\r\n");
	if (first == std::string::npos)
		return "";

	size_t last = str.find_last_not_of(" \t\r\n");
	return str.substr(first, (last - first + 1));
}

// Parse macro definition parameters (comma-separated identifiers)
// e.g., "TYPE, VALUE" -> ["TYPE", "VALUE"]
std::vector<std::string> Preprocessor::tokenizeParams(const std::string& params)
{
	std::vector<std::string> result;
	std::string current;

	for (char c : params)
	{
		if (c == ',')
		{
			std::string trimmed = trim(current);
			if (!trimmed.empty())
			{
				result.push_back(trimmed);
			}
			current.clear();
		}
		else
		{
			current += c;
		}
	}

	// Don't forget the last parameter
	std::string trimmed = trim(current);
	if (!trimmed.empty())
	{
		result.push_back(trimmed);
	}

	return result;
}

// Parse macro invocation arguments (can have nested parens and complex expressions)
std::vector<std::string> Preprocessor::tokenizeArgs(const std::string& args)
{
	std::vector<std::string> result;
	std::string currentArg;
	int parenDepth = 0;

	for (char c : args)
	{
		if (c == ',' && parenDepth == 0)
		{
			result.push_back(trim(currentArg));
			currentArg.clear();
		}
		else
		{
			if (c == '(') parenDepth++;
			if (c == ')') parenDepth--;
			currentArg += c;
		}
	}
	if (!currentArg.empty())
	{
		result.push_back(trim(currentArg));
	}

	return result;
}
