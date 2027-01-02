#include "lexer.h"
#include <cstring>
#include <cctype>
#include <algorithm>
#include <sstream>

LexerError::LexerError(const Token& token, const std::string& fallbackFilename)
	: std::runtime_error(Lexer::formatUnknownCharacterMessage(token, fallbackFilename)),
	  filename_(token.filename.empty() ? fallbackFilename : token.filename),
	  line_(token.line),
	  column_(token.column),
	  lexeme_(token.lexeme)
{
}

namespace
{
// A FORM FEED AND A VERTICAL TAB ARE NOT WHITESPACE TO the established compiler - they are
// invalid input. `return<FF>t*2.0;` in ordinary code is
// "error C0000: syntax error, unexpected $undef" there, and std::isspace
// accepts both, so skipping them silently made us accept a program the
// established compiler refuses.
//
// Doing it HERE rather than in the preprocessor is what makes the whole
// measured table come out right: the character only matters when it reaches
// the token stream, so a form feed inside a comment, inside a discarded #if
// region, inside a #pragma, or in the body of a macro that is never expanded
// stays harmless - all four are accepted by the established compiler - while one in code,
// or in a macro body that IS expanded, is refused.
//
// It surfaces as our ordinary "unknown character" diagnostic rather than the
// established compiler's C0000 wording; both refuse and write nothing, and the guard
// pins the class rather than the text.
bool isSkippableSpace(char c)
{
	return c != '\f' && c != '\v' &&
	       std::isspace(static_cast<unsigned char>(c));
}
}  // namespace

std::string Lexer::formatUnknownCharacterMessage(
	const Token& token,
	const std::string& fallbackFilename)
{
	const std::string& where = token.filename.empty() ? fallbackFilename : token.filename;
	return where + ":" + std::to_string(token.line) + ":" +
		std::to_string(token.column) + ": error: unknown character '" +
		token.lexeme + "'";
}

Lexer::Lexer(
	const std::string& source,
	const std::string& filename,
	int startLine,
	int startColumn)
	: source(source), filename(filename), currentPos(0), line(startLine), column(startColumn)
{
}

std::unordered_map<std::string, TokenType> Lexer::makeKeywords() {
    std::unordered_map<std::string, TokenType> keywords;
    // Cg types
    keywords["void"] = TokenType::KW_VOID;
    keywords["float"] = TokenType::KW_FLOAT;
    keywords["float2"] = TokenType::KW_FLOAT2;
    keywords["float3"] = TokenType::KW_FLOAT3;
    keywords["float4"] = TokenType::KW_FLOAT4;
    keywords["float2x2"] = TokenType::KW_FLOAT2X2;
    keywords["float3x3"] = TokenType::KW_FLOAT3X3;
    keywords["float4x4"] = TokenType::KW_FLOAT4X4;

    // `double` is `float` on this target: an alias, the same token
    // (double-alias; measured: `static const double K = 1.0/3.0` folds to
    // the fp32 0.33333334, and double1..4, double2x2 and double4x4 are all
    // accepted).  The rectangular doubleRxC names alias in the parser.
    keywords["double"] = TokenType::KW_FLOAT;
    keywords["double2"] = TokenType::KW_FLOAT2;
    keywords["double3"] = TokenType::KW_FLOAT3;
    keywords["double4"] = TokenType::KW_FLOAT4;
    keywords["double2x2"] = TokenType::KW_FLOAT2X2;
    keywords["double3x3"] = TokenType::KW_FLOAT3X3;
    keywords["double4x4"] = TokenType::KW_FLOAT4X4;

    keywords["half"] = TokenType::KW_HALF;
    keywords["half2"] = TokenType::KW_HALF2;
    keywords["half3"] = TokenType::KW_HALF3;
    keywords["half4"] = TokenType::KW_HALF4;
    keywords["half2x2"] = TokenType::KW_HALF2X2;
    keywords["half3x3"] = TokenType::KW_HALF3X3;
    keywords["half4x4"] = TokenType::KW_HALF4X4;

    keywords["fixed"] = TokenType::KW_FIXED;
    keywords["fixed2"] = TokenType::KW_FIXED2;
    keywords["fixed3"] = TokenType::KW_FIXED3;
    keywords["fixed4"] = TokenType::KW_FIXED4;

    keywords["int"] = TokenType::KW_INT;
    keywords["int2"] = TokenType::KW_INT2;
    keywords["int3"] = TokenType::KW_INT3;
    keywords["int4"] = TokenType::KW_INT4;

    // Add unsigned types
    keywords["uint"] = TokenType::KW_UINT;
    keywords["unsigned"] = TokenType::KW_UINT;

    // Add signed modifier (signed alone = signed int, which is just int)
    keywords["signed"] = TokenType::KW_INT;

    keywords["bool"] = TokenType::KW_BOOL;
    keywords["bool2"] = TokenType::KW_BOOL2;
    keywords["bool3"] = TokenType::KW_BOOL3;
    keywords["bool4"] = TokenType::KW_BOOL4;
    keywords["char"] = TokenType::KW_CHAR;
    keywords["char2"] = TokenType::KW_CHAR2;
    keywords["char3"] = TokenType::KW_CHAR3;
    keywords["char4"] = TokenType::KW_CHAR4;
    keywords["uchar"] = TokenType::KW_UCHAR;
    keywords["uchar2"] = TokenType::KW_UCHAR2;
    keywords["uchar3"] = TokenType::KW_UCHAR3;
    keywords["uchar4"] = TokenType::KW_UCHAR4;
    keywords["short"] = TokenType::KW_SHORT;
    keywords["short2"] = TokenType::KW_SHORT2;
    keywords["short3"] = TokenType::KW_SHORT3;
    keywords["short4"] = TokenType::KW_SHORT4;
    keywords["ushort"] = TokenType::KW_USHORT;
    keywords["ushort2"] = TokenType::KW_USHORT2;
    keywords["ushort3"] = TokenType::KW_USHORT3;
    keywords["ushort4"] = TokenType::KW_USHORT4;
    keywords["uint2"] = TokenType::KW_UINT2;
    keywords["uint3"] = TokenType::KW_UINT3;
    keywords["uint4"] = TokenType::KW_UINT4;

    // Samplers
    keywords["sampler"] = TokenType::KW_SAMPLER;
    keywords["sampler1D"] = TokenType::KW_SAMPLER1D;
    keywords["sampler2D"] = TokenType::KW_SAMPLER2D;
    keywords["sampler3D"] = TokenType::KW_SAMPLER3D;
    keywords["samplerCUBE"] = TokenType::KW_SAMPLERCUBE;
    keywords["samplerRECT"] = TokenType::KW_SAMPLERRECT;

    // Legacy texture-object spellings: the established compiler compiles each one
    // byte-identically to the matching sampler type, in both profiles.
    keywords["texobj1D"] = TokenType::KW_SAMPLER1D;
    keywords["texobj2D"] = TokenType::KW_SAMPLER2D;
    keywords["texobj3D"] = TokenType::KW_SAMPLER3D;
    keywords["texobjCUBE"] = TokenType::KW_SAMPLERCUBE;
    keywords["texobjRECT"] = TokenType::KW_SAMPLERRECT;

    keywords["isampler1D"] = TokenType::KW_ISAMPLER1D;
    keywords["isampler2D"] = TokenType::KW_ISAMPLER2D;
    keywords["isampler3D"] = TokenType::KW_ISAMPLER3D;
    keywords["isamplerCUBE"] = TokenType::KW_ISAMPLERCUBE;

    keywords["usampler1D"] = TokenType::KW_USAMPLER1D;
    keywords["usampler2D"] = TokenType::KW_USAMPLER2D;
    keywords["usampler3D"] = TokenType::KW_USAMPLER3D;
    keywords["usamplerCUBE"] = TokenType::KW_USAMPLERCUBE;

    // texobj<K> is the Cg 1.x spelling of sampler<K> and is what the
    // platform ABI's samples use: 109 texobj2D and 2 texobj3D occurrences,
    // and every one of them an unknown type name here.  Measured against
    // the established compiler, the two spellings of the same program compile to
    // byte-identical containers - sampled and declared-but-unused alike, so
    // the parameter table records them the same way too.  An alias, not a
    // type: same token, nothing downstream needs to know (texobj-sampler-alias).
    //
    // These five and no more.  The established compiler REJECTS texobj2DShadow and
    // texobjRECTShadow with a syntax error at the identifier, so the family
    // stops where measurement says it stops, not where the pattern suggests.
    keywords["texobj1D"] = TokenType::KW_SAMPLER1D;
    keywords["texobj2D"] = TokenType::KW_SAMPLER2D;
    keywords["texobj3D"] = TokenType::KW_SAMPLER3D;
    keywords["texobjCUBE"] = TokenType::KW_SAMPLERCUBE;
    keywords["texobjRECT"] = TokenType::KW_SAMPLERRECT;

    // Storage
    keywords["uniform"] = TokenType::KW_UNIFORM;
    keywords["in"] = TokenType::KW_IN;
    keywords["out"] = TokenType::KW_OUT;
    keywords["inout"] = TokenType::KW_INOUT;
    keywords["const"] = TokenType::KW_CONST;
    keywords["static"] = TokenType::KW_STATIC;
    // `inline` is a hint the hardware compiler accepts and ignores; the
    // parser drops it on a function and refuses it on anything else.
    keywords["inline"] = TokenType::KW_INLINE;
    keywords["extern"] = TokenType::KW_EXTERN;
    keywords["packed"] = TokenType::KW_PACKED;
    keywords["row_major"] = TokenType::KW_ROW_MAJOR;
    keywords["column_major"] = TokenType::KW_COLUMN_MAJOR;

    // PSVita extensions
    keywords["__regformat"] = TokenType::KW_REGFORMAT;
    keywords["__nativecolor"] = TokenType::KW_NATIVECOLOR;
    keywords["__nostrip"] = TokenType::KW_NOSTRIP;
    keywords["__msaa"] = TokenType::KW_MSAA;
    keywords["__msaa2x"] = TokenType::KW_MSAA2X;
    keywords["__msaa4x"] = TokenType::KW_MSAA4X;
    keywords["__attribute__"] = TokenType::KW_ATTRIBUTE;

    // Control flow
    keywords["if"] = TokenType::KW_IF;
    keywords["else"] = TokenType::KW_ELSE;
    keywords["for"] = TokenType::KW_FOR;
    keywords["while"] = TokenType::KW_WHILE;
    keywords["do"] = TokenType::KW_DO;
    keywords["break"] = TokenType::KW_BREAK;
    keywords["continue"] = TokenType::KW_CONTINUE;
    keywords["return"] = TokenType::KW_RETURN;
    keywords["switch"] = TokenType::KW_SWITCH;
    keywords["case"] = TokenType::KW_CASE;
    keywords["default"] = TokenType::KW_DEFAULT;
    keywords["discard"] = TokenType::KW_DISCARD;

    keywords["struct"] = TokenType::KW_STRUCT;
    keywords["typedef"] = TokenType::KW_TYPEDEF;
    keywords["sizeof"] = TokenType::KW_SIZEOF;
    return keywords;
}

bool Lexer::parseLineMarker(const std::string& directive,
                            int& lineOut,
                            std::string& fileOut,
                            bool* bareOut,
                            std::string* reasonOut)
{
    // Accepts `#line 12 "file"` and the bare `# 12 "file"` form.  Anything
    // else - #pragma above all - is rejected: a directive we do not
    // understand must not move the line count, because a location that is
    // confidently wrong is worse than the one we already have.
    size_t i = 0;
    if (i < directive.size() && directive[i] == '#')
        i++;

    while (i < directive.size() && (directive[i] == ' ' || directive[i] == '\t'))
        i++;

    if (directive.compare(i, 4, "line") == 0)
    {
        i += 4;
        // "line" must be a whole word - `#linear` is not a line marker.
        if (i < directive.size() && directive[i] != ' ' && directive[i] != '\t')
            return false;
        while (i < directive.size() && (directive[i] == ' ' || directive[i] == '\t'))
            i++;
    }

    if (i >= directive.size() || !std::isdigit(static_cast<unsigned char>(directive[i])))
        return false;

    const auto at = [&](size_t k) {
        return k < directive.size() ? static_cast<unsigned char>(directive[k]) : 0;
    };
    const auto malformed = [&](const std::string& reason) {
        if (reasonOut) *reasonOut = reason;
        return false;
    };

    // The number is read as a whole, as on the established compiler.
    int base = 10;
    if (at(i) == '0' && (at(i + 1) == 'x' || at(i + 1) == 'X'))
    {
        base = 16;
        i += 2;
        if (!std::isxdigit(at(i)))
            return malformed("error in hex constant");
    }
    size_t end = i;
    while (base == 16 ? std::isxdigit(at(end)) : std::isdigit(at(end)))
        end++;

    if (base == 10)
    {
        // `30.5`, `30f`, `30h`, `30x` and `30e0` are not integers: the line
        // says nothing.  This comes before the octal check, `09.5` is fine.
        const int next = at(end);
        if (next != 0 && std::strchr(".fFhHxX", next))
            return false;
        if (next == 'e' || next == 'E')
        {
            const bool sign = at(end + 1) == '+' || at(end + 1) == '-';
            return std::isdigit(at(end + (sign ? 2 : 1)))
                ? false : malformed("error in floating point exponent");
        }
        if (at(i) == '0' && end > i + 1)
            base = 8;
    }

    unsigned long long value = 0;
    for (; i < end; i++)
    {
        const int c = at(i);
        if (base == 8 && c > '7')
            return malformed(std::string("invalid digit '") + static_cast<char>(c) + "' in octal constant");
        value = value * base + (std::isdigit(c) ? c - '0' : std::tolower(c) - 'a' + 10);
        if (value > 0xFFFFFFFFULL)
            return malformed("integer constant overflow");
    }
    while (at(i) == 'u' || at(i) == 'U')
        i++;
    if (std::isalpha(at(i)))
        return malformed(std::string("invalid char '") + static_cast<char>(at(i)) + "' in integer constant suffix");
    if (value > 100000000ULL)  // absurd; refuse rather than wrap
        return false;
    lineOut = static_cast<int>(value);
    if (bareOut) *bareOut = i >= directive.size();

    // The optional file name follows, quoted.  A marker with no name leaves
    // the current file alone, which is the C rule.
    fileOut.clear();
    while (i < directive.size() && (directive[i] == ' ' || directive[i] == '\t'))
        i++;
    if (i < directive.size() && directive[i] == '"')
    {
        const size_t open = i + 1;
        const size_t close = directive.find('"', open);
        if (close != std::string::npos)
            fileOut = directive.substr(open, close - open);
    }
    return true;
}

void Lexer::applyLineDirective(const std::string& directive)
{
    int markerLine = 0;
    std::string markerFile;
    if (!parseLineMarker(directive, markerLine, markerFile))
        return;

    // Taking the file name is what keeps a diagnostic raised inside the
    // embedded header, or inside an included file, from being reported
    // against the file that pulled it in.
    if (!markerFile.empty())
        filename = markerFile;

    // The marker names the line of the text that FOLLOWS it, and the
    // newline terminating it has already been consumed by the caller.
    line = markerLine;
    column = 1;
}

std::vector<Token> Lexer::tokenize()
{
    std::vector<Token> tokens;
    size_t previousEnd = 0;

    while(!isAtEnd())
    {
        skipWhiteSpaceAndComments();
        if (isAtEnd())
            break;

        // Skip preprocessor directives that pass through (leftover from preprocessor output)
        // This includes #line directives and #pragma directives
        // Only skip if # is followed by a directive name (not ## which is token pasting)
        if (peek() == '#' && peek(1) != '#')
        {
            // Check if this looks like a preprocessor directive:
            // - 'l' for "#line"
            // - 'p' for "#pragma"
            // - digit (like "#1 filename")
            // - space/tab followed by line/pragma
            char next = peek(1);
            if (next == 'l' || next == 'p' || std::isdigit(next) || next == ' ' || next == '\t')
            {
                // CAPTURE the directive while skipping it.  Throwing the
                // text away is why every diagnostic from this lexer named
                // the wrong line: the driver composes the unit as
                // `#line 1 "<builtin>"` + the embedded header +
                // `#line 1 "<input>"` + the user's source, and with the
                // markers ignored a token carried its physical line in
                // that stream - the source line plus 154 in the default
                // composition, plus 1 under --no-stdlib.  Columns were
                // always right, which is what made it look like an
                // off-by-one rather than a marker nobody read
                // (diagnostic-source-location).
                std::string directive;
                while (!isAtEnd() && peek() != '\n')
                {
                    directive += advance();
                }
                if (!isAtEnd() && peek() == '\n')
                {
                    advance(); // consume the newline
                }
                applyLineDirective(directive);
                continue;
            }
        }

        const bool touches = currentPos == previousEnd;
        Token token = nextToken();
        if (token.type == TokenType::UNKNOWN)
            throw LexerError(token, filename);
        token.afterNumber = touches && token.type == TokenType::IDENTIFIER && !tokens.empty() &&
                            tokens.back().type == TokenType::NUMBER;
        previousEnd = currentPos;
        tokens.push_back(token);
	}

    tokens.push_back({TokenType::END_OF_FILE, "", line, column, filename});
	return tokens;
}

std::vector<Token> Lexer::tokenizeWithPreprocessor()
{
    std::vector<Token> tokens;

    while(!isAtEnd()) 
    {
        skipWhitespace();
        if (isAtEnd())
            break;

		// Check for preprocessor directive at start of line
        if (peek() == '#' && column == 1)
        {
            advance(); // Consume '#'

			tokens.push_back(scanPreprocessorDirective());
            if(peek() == '\n') // Handle newline after directive
            {
                advance();
				tokens.push_back({ TokenType::NEWLINE, "\n", line - 1, column, filename });
			}
        }
        else
        {
            Token token = nextToken(false);
            if (token.type == TokenType::UNKNOWN)
                throw LexerError(token, filename);
            tokens.push_back(token);
		}
    }
    tokens.push_back({TokenType::END_OF_FILE, "", line, column, filename});
    return tokens;
}

bool Lexer::isAtEnd() const 
{
    return currentPos >= source.length();
}

char Lexer::peek(size_t offset) const 
{
    if (currentPos + offset >= source.length())
        return '\0';

    return source[currentPos + offset];
}

char Lexer::advance() 
{
    if (isAtEnd())
        return '\0';

    char c = source[currentPos++];
    if (c == '\n') 
    {
        line++;
        column = 1;
    } 
    else 
    {
        column++;
    }
    return c;
}

// Command line parameters have an option to preserve comments when preprocessing so we want seperate functions to skip whitespace and comments

void Lexer::skipWhitespace() 
{
    while (!isAtEnd()) 
    {
        if (isSkippableSpace(peek()))
        {
            advance();
        }
        else
            break;
    }
}

void Lexer::skipWhiteSpaceAndComments() 
{
    while (!isAtEnd()) 
    {
        if (isSkippableSpace(peek())) 
        {
            advance();
        } 
        else if (peek() == '/' && peek(1) == '/') 
        {
            // Single-line comment
            while (peek() != '\n' && !isAtEnd()) 
                advance();
        } 
        else if (peek() == '/' && peek(1) == '*') 
        {
            // Multi-line comment
            advance(); // Consume '/'
            advance(); // Consume '*'
            while (!isAtEnd()) 
            {
                if ((peek() == '*' && peek(1) == '/'))
                {
					advance(); // Consume '*'
                    advance(); // Consume '/'
					break;
                }
				advance();
            }
        } 
        else 
        {
            break;
        }
    }
}

Token Lexer::nextToken(bool keepPreprocessor)
{
	int startLine = line;
	int startColumn = column;
	char c = advance();

	// Identifiers and keywords
    if (std::isalpha(c) || c == '_') 
    {
        return scanIdentifierOrKeyword(startLine, startColumn);
	}

	// Numbers
    if (std::isdigit(c))
    {
		return scanNumber(startLine, startColumn);
    }

    // String literals
    if(c == '"')
    {
        return scanString(startLine, startColumn);
	}

    // Operators and punctuation
    switch (c) 
    {
    case '+':
        if (peek() == '+')
        {
            advance();
            return { TokenType::OP_INCREMENT, "++", startLine, startColumn };
        }
        if (peek() == '=')
        {
            advance();
            return { TokenType::OP_PLUS_ASSIGN, "+=", startLine, startColumn };
        }

        return { TokenType::OP_PLUS, "+", startLine, startColumn };

    case '-':
        if (peek() == '-')
        {
            advance();
            return { TokenType::OP_DECREMENT, "--", startLine, startColumn };
        }
        if (peek() == '=')
        {
            advance();
            return { TokenType::OP_MINUS_ASSIGN, "-=", startLine, startColumn };
        }

        return { TokenType::OP_MINUS, "-", startLine, startColumn };

    case '*':
        if (peek() == '=')
        {
            advance();
            return { TokenType::OP_MULTIPLY_ASSIGN, "*=", startLine, startColumn };
        }

        return { TokenType::OP_MULTIPLY, "*", startLine, startColumn };

    case '/':
        if (peek() == '=') 
        {
            advance();
            return { TokenType::OP_DIVIDE_ASSIGN, "/=", startLine, startColumn };
        }

        return { TokenType::OP_DIVIDE, "/", startLine, startColumn };

    case '%':
        if (peek() == '=')
        {
            advance();
            return { TokenType::OP_MODULO_ASSIGN, "%=", startLine, startColumn };
        }

        return { TokenType::OP_MODULO, "%", startLine, startColumn };

    case '=':
        if (peek() == '=')
        {
            advance();
            return { TokenType::OP_EQUAL, "==", startLine, startColumn };
        }

        return { TokenType::OP_ASSIGN, "=", startLine, startColumn };

    case '!':
        if (peek() == '=')
        {
            advance();
            return { TokenType::OP_NOT_EQUAL, "!=", startLine, startColumn };
        }

        return { TokenType::OP_LOGICAL_NOT, "!", startLine, startColumn };

    case '<':
        if (peek() == '<')
        {
            advance();
            if (peek() == '=')
            {
                advance();
                return { TokenType::OP_SHIFT_LEFT_ASSIGN, "<<=", startLine, startColumn };
            }
            return { TokenType::OP_SHIFT_LEFT, "<<", startLine, startColumn };
        }
        if (peek() == '=')
        {
            advance();
            return { TokenType::OP_LESS_EQUAL, "<=", startLine, startColumn };
        }

        return { TokenType::OP_LESS, "<", startLine, startColumn };

    case '>':
        if (peek() == '>')
        {
            advance();
            if (peek() == '=')
            {
                advance();
                return { TokenType::OP_SHIFT_RIGHT_ASSIGN, ">>=", startLine, startColumn };
            }
            return { TokenType::OP_SHIFT_RIGHT, ">>", startLine, startColumn };
        }
        if (peek() == '=') 
        {
            advance();
            return { TokenType::OP_GREATER_EQUAL, ">=", startLine, startColumn };
        }

        return { TokenType::OP_GREATER, ">", startLine, startColumn };

    case '&':
        if (peek() == '&') 
        {
            advance();
            return { TokenType::OP_LOGICAL_AND, "&&", startLine, startColumn };
        }

        if (peek() == '=')
        {
            advance();
            return { TokenType::OP_AND_ASSIGN, "&=", startLine, startColumn };
        }

        return { TokenType::OP_BITWISE_AND, "&", startLine, startColumn };

    case '|':
        if (peek() == '|') 
        {
            advance();
            return { TokenType::OP_LOGICAL_OR, "||", startLine, startColumn };
        }

        if (peek() == '=')
        {
            advance();
            return { TokenType::OP_OR_ASSIGN, "|=", startLine, startColumn };
        }

        return { TokenType::OP_BITWISE_OR, "|", startLine, startColumn };

    case '^':
        if (peek() == '=')
        {
            advance();
            return { TokenType::OP_XOR_ASSIGN, "^=", startLine, startColumn };
        }

        return { TokenType::OP_BITWISE_XOR, "^", startLine, startColumn };

    case '~':
        return { TokenType::OP_BITWISE_NOT, "~", startLine, startColumn };

    case ';': return { TokenType::SEMICOLON, ";", startLine, startColumn };
    case ',': return { TokenType::COMMA, ",", startLine, startColumn };
    case '.':
        if (std::isdigit(peek()))
        {
            return scanNumber(startLine, startColumn);
        }
        return { TokenType::DOT, ".", startLine, startColumn };
    case '(': return { TokenType::LPAREN, "(", startLine, startColumn };
    case ')': return { TokenType::RPAREN, ")", startLine, startColumn };
    case '{': return { TokenType::LBRACE, "{", startLine, startColumn };
    case '}': return { TokenType::RBRACE, "}", startLine, startColumn };
    case '[': return { TokenType::LBRACKET, "[", startLine, startColumn };
    case ']': return { TokenType::RBRACKET, "]", startLine, startColumn };
    case ':': return { TokenType::COLON, ":", startLine, startColumn };
    case '?': return { TokenType::QUESTION, "?", startLine, startColumn };

    case '#':
        if (peek() == '#')
        {
            advance();
            return { TokenType::OP_HASH_HASH, "##", startLine, startColumn };
        }
        return { TokenType::OP_HASH, "#", startLine, startColumn };

    default:
        return { TokenType::UNKNOWN, std::string(1, c), startLine, startColumn };
    }
}

Token Lexer::scanIdentifierOrKeyword(int startLine, int startColumn) 
{
    size_t start = currentPos - 1; // because we've already consumed the first character

    while (std::isalnum(peek()) || peek() == '_') 
    {
        advance();
    }

    std::string lexeme = source.substr(start, currentPos - start);

    static const auto keywords = makeKeywords();
    auto it = keywords.find(lexeme);
    if (it != keywords.end()) 
    {
        return { it->second, lexeme, startLine, startColumn, filename };
    }

    return { TokenType::IDENTIFIER, lexeme, startLine, startColumn, filename };
}

Token Lexer::scanNumber(int startLine, int startColumn) 
{
    size_t start = currentPos - 1; // because we've already consumed the first character
    char firstChar = source[start];
    bool hasDecimal = (firstChar == '.');
    bool hasExponent = false;
    bool hasFloatSuffix = false;
    // `1u`, `0xFFU`; a digit group before other letters (`2D` in a pasted
    // name, `1uv`) stays apart from them.
    const auto takeUnsignedSuffix = [&] {
        size_t n = 0;
        while (peek(n) == 'u' || peek(n) == 'U') ++n;
        if (std::isalnum(static_cast<unsigned char>(peek(n))) || peek(n) == '_') return;
        while (n-- > 0) advance();
    };

    // 0x..: its digits include e and f, so it has no exponent and no float suffix.
    if (firstChar == '0' && (peek() == 'x' || peek() == 'X'))
    {
        advance();
        while (std::isxdigit(static_cast<unsigned char>(peek()))) advance();
        takeUnsignedSuffix();
        return { TokenType::NUMBER, source.substr(start, currentPos - start), startLine, startColumn, filename };
    }

    // Integer part / digits
    while (std::isdigit(peek())) 
    {
        advance();
    }

    // Decimal part: at most one decimal point
    if (!hasDecimal && peek() == '.')
    {
        hasDecimal = true;
        advance(); // consume '.'
        while (std::isdigit(peek())) 
        {
            advance();
        }
    }

    // Scientific notation
    if (peek() == 'e' || peek() == 'E')
    {
        size_t lookahead = 1;
        if (peek(lookahead) == '+' || peek(lookahead) == '-')
            lookahead++;
        if (std::isdigit(peek(lookahead)))
        {
            hasExponent = true;
            advance(); // consume 'e' or 'E'
            if (peek() == '+' || peek() == '-') // optional sign
                advance();
            while (std::isdigit(peek()))
            {
                advance();
            }
        }
        else
        {
            // 'e' without digits is a malformed exponent (C0124 in reference)
            advance(); // consume 'e'
            if (peek() == '+' || peek() == '-')
                advance();
            return { TokenType::UNKNOWN, source.substr(start, currentPos - start), startLine, startColumn, filename };
        }
    }

    // Float suffix (f, h for half, F, H)
    if (peek() == 'f' || peek() == 'h' || peek() == 'F' || peek() == 'H')
    {
        hasFloatSuffix = true;
        advance(); // consume suffix
    }
    // 1.5x is a fixed; `1.xxxx` and names like `2x2` keep their letters.
    else if ((peek() == 'x' || peek() == 'X') &&
             !std::isalnum(static_cast<unsigned char>(peek(1))) && peek(1) != '_')
    {
        hasFloatSuffix = true;
        advance();
    }
    else if (!hasDecimal && !hasExponent)
        takeUnsignedSuffix();

    std::string lexeme = source.substr(start, currentPos - start);
    return { TokenType::NUMBER, lexeme, startLine, startColumn, filename };
}

Token Lexer::scanString(int startLine, int startColumn) 
{
    size_t start = currentPos; 
    
    // after the opening quote
    while (!isAtEnd() && peek() != '"') 
    {
        if (peek() == '\\' && peek(1) == '"') 
        {
            advance(); // Skip escaped quote
            if(!isAtEnd()) 
				advance(); // Consume the escaped quote
        }
        else
        {
            advance();
        }
    }

    if (isAtEnd())
    {
        // Unterminated string
        return { TokenType::UNKNOWN, "unterminated string", startLine, startColumn, filename};
    }

    advance(); // Consume closing quote

    // Now extract the lexeme including both quotes
    // start-1 is the opening quote, currentPos is just past the closing quote
    std::string lexeme = source.substr(start - 1, currentPos - start + 1);

    return { TokenType::STRING, lexeme, startLine, startColumn, filename };
}

Token Lexer::scanPreprocessorDirective() 
{
    int startLine = line;
    int startColumn = column;
    size_t start = currentPos - 1; // include '#'

    while (!isAtEnd() && peek() != '\n') 
    {
        advance();
    }

    std::string lexeme = source.substr(start, currentPos - start);
    return { TokenType::PP_DIRECTIVE, lexeme, startLine, startColumn, filename };
}
