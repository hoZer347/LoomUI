#include "CodeSyntax.h"

#include "Text.h"

#include <algorithm>
#include <array>
#include <cctype>
#include <span>


namespace Loom::CodeSyntax
{
	namespace
	{
		using Words = std::span<const std::string_view>;

		constexpr size_t npos = std::string_view::npos;
		constexpr unsigned char first_non_ascii = 0x80;
		constexpr size_t lower_buffer = 24;
		constexpr size_t max_heading_level = 6;
		constexpr size_t max_heading_indent = 3;
		constexpr size_t fence_length = 3;
		constexpr size_t triple_length = 3;
		constexpr size_t prefix_length = 2;
		constexpr std::string_view block_close = "*/";
		constexpr std::string_view powershell_block_close = "#>";
		constexpr std::string_view html_comment_open = "<!--";
		constexpr std::string_view html_comment_close = "-->";
		constexpr std::string_view tag_separators = " \t\r\n,";
		constexpr std::string_view bash_word_extras = "-./";
		constexpr std::string_view cmake_word_extras = "._-/+";
		constexpr std::string_view bash_special_variables = "@*#?$!-";
		constexpr std::string_view bash_comment_before = " \t;|&(";
		constexpr std::string_view css_selector_extras = ".#:-*&%";
		constexpr std::string_view string_prefix_letters = "rRbBfFuU";
		constexpr std::string_view directive_name_include = "include";
		constexpr std::string_view directive_name_import = "import";
		constexpr std::string_view directive_name_include_next = "include_next";
		constexpr std::string_view important_word = "important";
		constexpr std::string_view type_suffix = "_t";
		constexpr std::string_view diff_header_plus = "+++";
		constexpr std::string_view diff_header_minus = "---";
		constexpr std::string_view diff_hunk = "@@";
		constexpr std::string_view diff_command = "diff ";
		constexpr std::string_view diff_index = "index ";

		template <size_t N>
		constexpr std::array<std::string_view, N> Sorted(std::array<std::string_view, N> words)
		{
			std::ranges::sort(words);

			return words;
		};

		#pragma region Word lists

		constexpr auto cpp_keywords = Sorted(std::to_array<std::string_view>({
			"alignas", "alignof", "and", "and_eq", "asm", "bitand", "bitor", "break", "case", "catch", "class", "co_await", "co_return", "co_yield",
			"compl", "concept", "const", "const_cast", "consteval", "constexpr", "constinit", "continue", "decltype", "default", "delete", "do",
			"dynamic_cast", "else", "enum", "explicit", "export", "extern", "false", "final", "for", "friend", "goto", "if", "inline", "mutable",
			"namespace", "new", "noexcept", "not", "not_eq", "nullptr", "operator", "or", "or_eq", "override", "private", "protected", "public",
			"register", "reinterpret_cast", "requires", "return", "sizeof", "static", "static_assert", "static_cast", "struct", "switch", "template",
			"this", "thread_local", "throw", "true", "try", "typedef", "typeid", "typename", "union", "using", "virtual", "volatile", "while", "xor",
			"xor_eq" }));

		constexpr auto cpp_types = Sorted(std::to_array<std::string_view>({
			"auto", "bool", "char", "char16_t", "char32_t", "char8_t", "double", "float", "int", "long", "short", "signed", "unsigned", "void",
			"wchar_t" }));

		constexpr auto c_keywords = Sorted(std::to_array<std::string_view>({
			"NULL", "auto", "break", "case", "const", "continue", "default", "do", "else", "enum", "extern", "false", "for", "goto", "if", "inline",
			"nullptr", "register", "restrict", "return", "sizeof", "static", "struct", "switch", "true", "typedef", "union", "volatile", "while" }));

		constexpr auto c_types = Sorted(std::to_array<std::string_view>({
			"_Bool", "bool", "char", "double", "float", "int", "long", "short", "signed", "unsigned", "void", "wchar_t" }));

		constexpr auto csharp_keywords = Sorted(std::to_array<std::string_view>({
			"abstract", "as", "async", "await", "base", "break", "case", "catch", "checked", "class", "const", "continue", "default", "delegate",
			"do", "else", "enum", "event", "explicit", "extern", "false", "finally", "fixed", "for", "foreach", "get", "global", "goto", "if",
			"implicit", "in", "init", "interface", "internal", "is", "lock", "namespace", "new", "null", "operator", "out", "override", "params",
			"partial", "private", "protected", "public", "readonly", "record", "ref", "return", "sealed", "set", "sizeof", "stackalloc", "static",
			"struct", "switch", "this", "throw", "true", "try", "typeof", "unchecked", "unsafe", "using", "virtual", "volatile", "when", "where",
			"while", "with", "yield" }));

		constexpr auto csharp_types = Sorted(std::to_array<std::string_view>({
			"bool", "byte", "char", "decimal", "double", "dynamic", "float", "int", "long", "nint", "nuint", "object", "sbyte", "short", "string",
			"uint", "ulong", "ushort", "var", "void" }));

		constexpr auto rust_keywords = Sorted(std::to_array<std::string_view>({
			"Self", "as", "async", "await", "break", "const", "continue", "crate", "dyn", "else", "enum", "extern", "false", "fn", "for", "if",
			"impl", "in", "let", "loop", "match", "mod", "move", "mut", "pub", "ref", "return", "self", "static", "struct", "super", "trait", "true",
			"type", "unsafe", "use", "where", "while" }));

		constexpr auto rust_types = Sorted(std::to_array<std::string_view>({
			"Box", "Option", "String", "Vec", "bool", "char", "f32", "f64", "i128", "i16", "i32", "i64", "i8", "isize", "str", "u128", "u16", "u32",
			"u64", "u8", "usize" }));

		constexpr auto javascript_keywords = Sorted(std::to_array<std::string_view>({
			"async", "await", "break", "case", "catch", "class", "const", "continue", "debugger", "default", "delete", "do", "else", "export",
			"extends", "false", "finally", "for", "function", "if", "import", "in", "instanceof", "let", "new", "null", "of", "return", "static",
			"super", "switch", "this", "throw", "true", "try", "typeof", "undefined", "var", "void", "while", "with", "yield" }));

		constexpr auto typescript_keywords = Sorted(std::to_array<std::string_view>({
			"abstract", "as", "declare", "enum", "implements", "infer", "interface", "is", "keyof", "module", "namespace", "override", "private",
			"protected", "public", "readonly", "satisfies", "type" }));

		constexpr auto typescript_types = Sorted(std::to_array<std::string_view>({
			"any", "bigint", "boolean", "never", "number", "object", "string", "symbol", "unknown" }));

		constexpr auto python_keywords = Sorted(std::to_array<std::string_view>({
			"False", "None", "True", "and", "as", "assert", "async", "await", "break", "class", "continue", "def", "del", "elif", "else", "except",
			"finally", "for", "from", "global", "if", "import", "in", "is", "lambda", "nonlocal", "not", "or", "pass", "raise", "return", "try",
			"while", "with", "yield" }));

		constexpr auto python_types = Sorted(std::to_array<std::string_view>({
			"bool", "bytearray", "bytes", "complex", "dict", "float", "frozenset", "int", "list", "object", "set", "str", "tuple" }));

		constexpr auto powershell_keywords = Sorted(std::to_array<std::string_view>({
			"begin", "break", "catch", "class", "continue", "data", "do", "dynamicparam", "else", "elseif", "end", "enum", "exit", "filter",
			"finally", "for", "foreach", "from", "function", "hidden", "if", "in", "param", "process", "return", "static", "switch", "throw",
			"trap", "try", "until", "using", "var", "while" }));

		constexpr auto powershell_operators = Sorted(std::to_array<std::string_view>({
			"and", "as", "band", "bnot", "bor", "bxor", "ceq", "ceqi", "contains", "eq", "ge", "gt", "icontains", "ieq", "in", "is", "isnot", "join",
			"le", "like", "lt", "match", "ne", "not", "notcontains", "notin", "notlike", "notmatch", "or", "replace", "shl", "shr", "split",
			"xor" }));

		constexpr auto bash_keywords = Sorted(std::to_array<std::string_view>({
			"break", "case", "continue", "declare", "do", "done", "elif", "else", "esac", "eval", "exec", "exit", "export", "fi", "for", "function",
			"if", "in", "local", "readonly", "return", "select", "then", "unset", "until", "while" }));

		constexpr auto json_keywords = Sorted(std::to_array<std::string_view>({ "false", "null", "true" }));

		#pragma endregion

		#pragma region Characters

		bool IsDigit(const char c)
		{
			return c >= '0' && c <= '9';
		};

		bool IsAlpha(const char c)
		{
			return (c >= 'a' && c <= 'z') || (c >= 'A' && c <= 'Z');
		};

		bool IsAlnum(const char c)
		{
			return IsAlpha(c) || IsDigit(c);
		};

		bool IsUpper(const char c)
		{
			return c >= 'A' && c <= 'Z';
		};

		bool IsBlank(const char c)
		{
			return c == ' ' || c == '\t';
		};

		bool IsIdentStart(const char c)
		{
			return IsAlpha(c) || c == '_' || (unsigned char)c >= first_non_ascii;
		};

		bool IsIdentChar(const char c)
		{
			return IsIdentStart(c) || IsDigit(c);
		};

		bool Has(
			const Words words,
			const std::string_view word)
		{
			return std::ranges::binary_search(words, word);
		};

		bool HasNoCase(
			const Words words,
			const std::string_view word)
		{
			if (word.size() > lower_buffer)
				return false;

			std::array<char, lower_buffer> buffer;

			for (size_t i = 0; i < word.size(); ++i)
				buffer[i] = (char)std::tolower((unsigned char)word[i]);

			return Has(words, std::string_view(buffer.data(), word.size()));
		};

		size_t SkipBlanks(
			const std::string_view line,
			size_t i)
		{
			while (i < line.size() && IsBlank(line[i]))
				++i;

			return i;
		};

		size_t ScanWord(
			const std::string_view line,
			size_t i)
		{
			while (i < line.size() && IsIdentChar(line[i]))
				++i;

			return i;
		};

		size_t ScanWordWith(
			const std::string_view line,
			size_t i,
			const std::string_view extras)
		{
			while (i < line.size() && (IsIdentChar(line[i]) || extras.find(line[i]) != npos))
				++i;

			return i;
		};

		bool FollowedByParen(
			const std::string_view line,
			const size_t end,
			const bool allowBlanks)
		{
			const size_t at = allowBlanks ? SkipBlanks(line, end) : end;

			return at < line.size() && line[at] == '(';
		};

		size_t ScanDigits(
			const std::string_view line,
			size_t i,
			const char separator)
		{
			while (i < line.size())
			{
				const char c = line[i];

				if (IsDigit(c) || c == '_')
					++i;
				else if (separator != 0 && c == separator && i + 1 < line.size() && IsAlnum(line[i + 1]))
					i += 2;
				else
					break;
			};

			return i;
		};

		// The end of a number that starts at i: decimal, 0x, 0b and 0o forms, fractions, exponents, separators and a letter suffix.
		size_t ScanNumber(
			const std::string_view line,
			const size_t i,
			const char separator)
		{
			const size_t size = line.size();
			size_t j = i;

			if (line[j] == '0' && j + 1 < size && std::string_view("xXbBoO").find(line[j + 1]) != npos)
			{
				j += prefix_length;

				while (j < size && (IsAlnum(line[j]) || line[j] == '_' || (separator != 0 && line[j] == separator && j + 1 < size && IsAlnum(line[j + 1]))))
					++j;

				return j;
			};

			if (line[j] == '.')
				j = ScanDigits(line, j + 1, separator);
			else
			{
				j = ScanDigits(line, j, separator);

				if (j < size && line[j] == '.' && (j + 1 >= size || IsDigit(line[j + 1]) || !(IsIdentStart(line[j + 1]) || line[j + 1] == '.')))
					j = ScanDigits(line, j + 1, separator);
			};

			if (j < size && (line[j] == 'e' || line[j] == 'E'))
			{
				size_t k = j + 1;

				if (k < size && (line[k] == '+' || line[k] == '-'))
					++k;

				if (k < size && IsDigit(line[k]))
					j = ScanDigits(line, k, separator);
			};

			while (j < size && (IsAlnum(line[j]) || line[j] == '_'))
				++j;

			return j;
		};

		bool StartsNumber(
			const std::string_view line,
			const size_t i)
		{
			return IsDigit(line[i]) || (line[i] == '.' && i + 1 < line.size() && IsDigit(line[i + 1]));
		};

		// The end of a string body that starts at from, past the closing quote, or the line end when it is not closed on this line.
		size_t ScanBody(
			const std::string_view line,
			const size_t from,
			const char quote,
			const char escape,
			const bool doubled,
			bool& closed)
		{
			closed = false;
			size_t i = from;

			while (i < line.size())
			{
				const char c = line[i];

				if (escape != 0 && c == escape)
					i += 2;
				else if (c == quote)
				{
					if (doubled && i + 1 < line.size() && line[i + 1] == quote)
						i += 2;
					else
					{
						closed = true;

						return i + 1;
					};
				}
				else
					++i;
			};

			return line.size();
		};

		size_t FindEnd(
			const std::string_view line,
			const size_t from,
			const std::string_view terminator)
		{
			if (from > line.size())
				return npos;

			const size_t at = line.find(terminator, from);

			return at == npos ? npos : at + terminator.size();
		};

		size_t FindTripleEnd(
			const std::string_view line,
			const size_t from,
			const char quote)
		{
			size_t i = from;

			while (i < line.size())
			{
				if (line[i] == '\\')
					i += 2;
				else if (i + 2 < line.size() && line[i] == quote && line[i + 1] == quote && line[i + 2] == quote)
					return i + triple_length;
				else
					++i;
			};

			return npos;
		};

		size_t CountRun(
			const std::string_view line,
			const size_t from,
			const char c)
		{
			size_t end = from;

			while (end < line.size() && line[end] == c)
				++end;

			return end - from;
		};

		// The end of a "]" and level "=" and "]" closer at or after from, npos when there is none.
		size_t FindBracketClose(
			const std::string_view line,
			const size_t from,
			const size_t level)
		{
			size_t at = line.find(']', from);

			while (at != npos)
			{
				const size_t equals = CountRun(line, at + 1, '=');

				if (equals == level && at + 1 + level < line.size() && line[at + 1 + level] == ']')
					return at + level + prefix_length;

				at = line.find(']', at + 1);
			};

			return npos;
		};

		size_t FindRawEnd(
			const std::string_view line,
			const size_t from,
			const size_t hashes)
		{
			size_t at = line.find('"', from);

			while (at != npos)
			{
				if (CountRun(line, at + 1, '#') >= hashes)
					return at + 1 + hashes;

				at = line.find('"', at + 1);
			};

			return npos;
		};

		#pragma endregion

		#pragma region Emitter

		class Emitter final
		{
		public:
			explicit Emitter(std::vector<Span>& spans) :
				m_spans(spans)
			{
			};

			void SetFill(const Token token)
			{
				m_fill = token;
			};

			// Adds a token and fills any gap before it with the fill token, so callers only name what is not plain.
			void Add(
				const size_t begin,
				const size_t end,
				const Token token)
			{
				if (end <= m_position)
					return;

				if (begin > m_position)
					Push(m_position, begin, m_fill);

				Push(std::max(begin, m_position), end, token);
				m_position = end;
			};

			void Finish(const size_t size)
			{
				Add(m_position, size, m_fill);
			};

		private:
			void Push(
				const size_t begin,
				const size_t end,
				const Token token)
			{
				if (!m_spans.empty() && m_spans.back().token == token && m_spans.back().end == begin)
					m_spans.back().end = (uint32_t)end;
				else
					m_spans.push_back({ (uint32_t)begin, (uint32_t)end, token });
			};

			std::vector<Span>& m_spans;
			size_t m_position = 0;
			Token m_fill = Token::Plain;
		};

		#pragma endregion

		#pragma region C family

		struct CFamilyRules
		{
			Words keywords;
			Words extraKeywords;
			Words types;
			char separator;
			bool preprocessor;
			bool templateStrings;
			bool verbatimStrings;
			bool rust;
			bool upperCaseTypes;
			bool typeSuffix;
		};

		constexpr CFamilyRules cpp_rules
		{
			.keywords = Words(cpp_keywords), .extraKeywords = { }, .types = Words(cpp_types), .separator = '\'',
			.preprocessor = true, .templateStrings = false, .verbatimStrings = false, .rust = false, .upperCaseTypes = false, .typeSuffix = true,
		};

		constexpr CFamilyRules c_rules
		{
			.keywords = Words(c_keywords), .extraKeywords = { }, .types = Words(c_types), .separator = '\'',
			.preprocessor = true, .templateStrings = false, .verbatimStrings = false, .rust = false, .upperCaseTypes = false, .typeSuffix = true,
		};

		constexpr CFamilyRules csharp_rules
		{
			.keywords = Words(csharp_keywords), .extraKeywords = { }, .types = Words(csharp_types), .separator = '_',
			.preprocessor = true, .templateStrings = false, .verbatimStrings = true, .rust = false, .upperCaseTypes = true, .typeSuffix = false,
		};

		constexpr CFamilyRules rust_rules
		{
			.keywords = Words(rust_keywords), .extraKeywords = { }, .types = Words(rust_types), .separator = '_',
			.preprocessor = false, .templateStrings = false, .verbatimStrings = false, .rust = true, .upperCaseTypes = true, .typeSuffix = false,
		};

		constexpr CFamilyRules javascript_rules
		{
			.keywords = Words(javascript_keywords), .extraKeywords = { }, .types = { }, .separator = '_',
			.preprocessor = false, .templateStrings = true, .verbatimStrings = false, .rust = false, .upperCaseTypes = true, .typeSuffix = false,
		};

		constexpr CFamilyRules typescript_rules
		{
			.keywords = Words(javascript_keywords), .extraKeywords = Words(typescript_keywords), .types = Words(typescript_types), .separator = '_',
			.preprocessor = false, .templateStrings = true, .verbatimStrings = false, .rust = false, .upperCaseTypes = true, .typeSuffix = false,
		};

		void Put(
			Emitter& out,
			const bool directive,
			const size_t begin,
			const size_t end,
			const Token token)
		{
			out.Add(begin, end, directive ? Token::Preprocessor : token);
		};

		size_t FindBracketedEnd(
			const std::string_view line,
			const size_t from)
		{
			size_t depth = 0;

			for (size_t i = from; i < line.size(); ++i)
			{
				if (line[i] == '[')
					++depth;
				else if (line[i] == ']' && depth > 0 && --depth == 0)
					return i + 1;
			};

			return line.size();
		};

		bool EndsWith(
			const std::string_view word,
			const std::string_view suffix)
		{
			return word.size() > suffix.size() && word.substr(word.size() - suffix.size()) == suffix;
		};

		Token ClassifyCFamilyWord(
			const CFamilyRules& rules,
			const std::string_view word,
			const bool called)
		{
			if (Has(rules.keywords, word) || Has(rules.extraKeywords, word))
				return Token::Keyword;

			if (Has(rules.types, word) || (rules.typeSuffix && EndsWith(word, type_suffix)))
				return Token::Type;

			if (called)
				return Token::Function;

			if (rules.upperCaseTypes && IsUpper(word[0]))
				return Token::Type;

			return Token::Plain;
		};

		void TokeniseCFamily(
			const CFamilyRules& rules,
			const std::string_view line,
			State& state,
			Emitter& out)
		{
			const size_t size = line.size();
			size_t i = 0;
			bool directive = state.continued;
			bool atStart = !directive;

			state.continued = false;

			if (directive)
				out.SetFill(Token::Preprocessor);

			if (state.mode != Mode::None)
			{
				size_t end = size;
				bool closed = false;
				Token token = Token::String;

				if (state.mode == Mode::BlockComment)
				{
					const size_t found = FindEnd(line, 0, block_close);

					token = Token::Comment;
					closed = found != npos;
					end = closed ? found : size;
				}
				else if (state.mode == Mode::Template)
					end = ScanBody(line, 0, '`', '\\', false, closed);
				else if (state.mode == Mode::RawString)
				{
					const size_t found = FindRawEnd(line, 0, state.depth);

					closed = found != npos;
					end = closed ? found : size;
				}
				else if (state.mode == Mode::Verbatim)
					end = ScanBody(line, 0, '"', 0, true, closed);

				out.Add(0, end, token);

				if (!closed)
					return;

				state.mode = Mode::None;
				i = end;
				atStart = false;
			};

			while (i < size)
			{
				const char c = line[i];
				const char next = i + 1 < size ? line[i + 1] : '\0';
				const bool first = atStart;
				bool closed = false;

				if (IsBlank(c))
				{
					++i;

					continue;
				};

				atStart = false;

				if (c == '/' && next == '/')
				{
					out.Add(i, size, Token::Comment);

					break;
				};

				if (c == '/' && next == '*')
				{
					const size_t end = FindEnd(line, i + prefix_length, block_close);

					if (end == npos)
					{
						out.Add(i, size, Token::Comment);
						state.mode = Mode::BlockComment;

						return;
					};

					out.Add(i, end, Token::Comment);
					i = end;

					continue;
				};

				if (c == '#' && rules.preprocessor && first)
				{
					out.Add(i, i + 1, Token::Preprocessor);
					out.SetFill(Token::Preprocessor);
					directive = true;

					const size_t nameBegin = SkipBlanks(line, i + 1);
					const size_t nameEnd = ScanWord(line, nameBegin);
					const std::string_view name = line.substr(nameBegin, nameEnd - nameBegin);

					i = nameEnd;

					if (name == directive_name_include || name == directive_name_import || name == directive_name_include_next)
					{
						const size_t open = SkipBlanks(line, i);

						if (open < size && line[open] == '<')
						{
							const size_t close = line.find('>', open);
							const size_t end = close == npos ? size : close + 1;

							out.Add(open, end, Token::String);
							i = end;
						};
					};

					continue;
				};

				if (c == '#' && rules.rust && (next == '[' || (next == '!' && i + prefix_length < size && line[i + prefix_length] == '[')))
				{
					const size_t end = FindBracketedEnd(line, i);

					out.Add(i, end, Token::Preprocessor);
					i = end;

					continue;
				};

				if (rules.verbatimStrings && (c == '@' || c == '$'))
				{
					size_t quote = i;

					while (quote < size && quote < i + prefix_length && (line[quote] == '@' || line[quote] == '$'))
						++quote;

					if (quote < size && line[quote] == '"')
					{
						const bool verbatim = line.substr(i, quote - i).find('@') != npos;
						const size_t end = verbatim
							? ScanBody(line, quote + 1, '"', 0, true, closed)
							: ScanBody(line, quote + 1, '"', '\\', false, closed);

						out.Add(i, end, Token::String);

						if (verbatim && !closed)
						{
							state.mode = Mode::Verbatim;

							return;
						};

						i = end;

						continue;
					};
				};

				if (rules.rust && (c == 'r' || (c == 'b' && next == 'r')))
				{
					const size_t r = c == 'b' ? i + 1 : i;
					const size_t hashes = CountRun(line, r + 1, '#');
					const size_t quote = r + 1 + hashes;

					if (quote < size && line[quote] == '"')
					{
						const size_t found = FindRawEnd(line, quote + 1, hashes);

						if (found == npos)
						{
							out.Add(i, size, Token::String);
							state.mode = Mode::RawString;
							state.depth = (uint32_t)hashes;

							return;
						};

						out.Add(i, found, Token::String);
						i = found;

						continue;
					};
				};

				if (c == '"')
				{
					const size_t end = ScanBody(line, i + 1, '"', '\\', false, closed);

					out.Add(i, end, Token::String);
					i = end;

					continue;
				};

				if (c == '`' && rules.templateStrings)
				{
					const size_t end = ScanBody(line, i + 1, '`', '\\', false, closed);

					out.Add(i, end, Token::String);

					if (!closed)
					{
						state.mode = Mode::Template;

						return;
					};

					i = end;

					continue;
				};

				if (c == '\'')
				{
					if (rules.rust && IsIdentStart(next))
					{
						const size_t end = ScanWord(line, i + 1);

						if (end >= size || line[end] != '\'')
						{
							out.Add(i, end, Token::Type);
							i = end;

							continue;
						};
					};

					const size_t end = ScanBody(line, i + 1, '\'', '\\', false, closed);

					out.Add(i, end, Token::String);
					i = end;

					continue;
				};

				if (StartsNumber(line, i))
				{
					const size_t end = ScanNumber(line, i, rules.separator);

					Put(out, directive, i, end, Token::Number);
					i = end;

					continue;
				};

				if (IsIdentStart(c))
				{
					const size_t end = ScanWord(line, i);
					const std::string_view word = line.substr(i, end - i);
					Token token = ClassifyCFamilyWord(rules, word, FollowedByParen(line, end, true));
					size_t tokenEnd = end;

					if (rules.rust && end < size && line[end] == '!' && (end + 1 >= size || line[end + 1] != '=') && token != Token::Keyword)
					{
						token = Token::Function;
						tokenEnd = end + 1;
					};

					Put(out, directive, i, tokenEnd, token);
					i = tokenEnd;

					continue;
				};

				++i;
			};

			if (directive && size > 0 && line.back() == '\\')
				state.continued = true;
		};

		#pragma endregion

		#pragma region Python

		bool IsStringPrefix(const std::string_view word)
		{
			if (word.size() > prefix_length)
				return false;

			return std::ranges::all_of(word, [](const char c)
			{
				return string_prefix_letters.find(c) != npos;
			});
		};

		void TokenisePython(
			const std::string_view line,
			State& state,
			Emitter& out)
		{
			const size_t size = line.size();
			size_t i = 0;
			bool atStart = true;

			if (state.mode == Mode::TripleDouble || state.mode == Mode::TripleSingle)
			{
				const size_t end = FindTripleEnd(line, 0, state.mode == Mode::TripleDouble ? '"' : '\'');

				if (end == npos)
				{
					out.Add(0, size, Token::String);

					return;
				};

				out.Add(0, end, Token::String);
				state.mode = Mode::None;
				i = end;
				atStart = false;
			};

			while (i < size)
			{
				const char c = line[i];
				const bool first = atStart;
				size_t quote = npos;
				const size_t start = i;

				if (IsBlank(c))
				{
					++i;

					continue;
				};

				atStart = false;

				if (c == '#')
				{
					out.Add(i, size, Token::Comment);

					return;
				};

				if (c == '"' || c == '\'')
					quote = i;
				else if (IsIdentStart(c))
				{
					const size_t end = ScanWord(line, i);
					const std::string_view word = line.substr(i, end - i);

					if (end < size && (line[end] == '"' || line[end] == '\'') && IsStringPrefix(word))
						quote = end;
					else
					{
						Token token = Token::Plain;

						if (Has(python_keywords, word))
							token = Token::Keyword;
						else if (FollowedByParen(line, end, false))
							token = Token::Function;
						else if (Has(python_types, word))
							token = Token::Type;

						out.Add(i, end, token);
						i = end;

						continue;
					};
				};

				if (quote != npos)
				{
					const char mark = line[quote];
					bool closed = false;

					if (quote + prefix_length < size && line[quote + 1] == mark && line[quote + prefix_length] == mark)
					{
						const size_t end = FindTripleEnd(line, quote + triple_length, mark);

						if (end == npos)
						{
							out.Add(start, size, Token::String);
							state.mode = mark == '"' ? Mode::TripleDouble : Mode::TripleSingle;

							return;
						};

						out.Add(start, end, Token::String);
						i = end;

						continue;
					};

					const size_t end = ScanBody(line, quote + 1, mark, '\\', false, closed);

					out.Add(start, end, Token::String);
					i = end;

					continue;
				};

				if (c == '@' && first)
				{
					const size_t end = ScanWordWith(line, i + 1, ".");

					out.Add(i, end, Token::Preprocessor);
					i = end;

					continue;
				};

				if (StartsNumber(line, i))
				{
					const size_t end = ScanNumber(line, i, 0);

					out.Add(i, end, Token::Number);
					i = end;

					continue;
				};

				++i;
			};
		};

		#pragma endregion

		#pragma region PowerShell

		size_t ScanPowerShellVariable(
			const std::string_view line,
			const size_t i)
		{
			if (i + 1 >= line.size())
				return i;

			if (line[i + 1] == '{')
			{
				const size_t close = line.find('}', i + 1);

				return close == npos ? line.size() : close + 1;
			};

			if (IsIdentStart(line[i + 1]))
			{
				size_t end = ScanWord(line, i + 1);

				if (end + 1 < line.size() && line[end] == ':' && IsIdentStart(line[end + 1]))
					end = ScanWord(line, end + 1);

				return end;
			};

			if (line[i + 1] == '$' || line[i + 1] == '?' || line[i + 1] == '^')
				return i + prefix_length;

			return i;
		};

		size_t ScanPowerShellType(
			const std::string_view line,
			const size_t i)
		{
			size_t j = i + 1;

			if (j >= line.size() || !IsAlpha(line[j]))
				return i;

			while (j < line.size())
			{
				if (IsIdentChar(line[j]) || line[j] == '.' || line[j] == ',' || line[j] == '`')
					++j;
				else if (line[j] == '[' && j + 1 < line.size() && line[j + 1] == ']')
					j += prefix_length;
				else
					break;
			};

			return j < line.size() && line[j] == ']' ? j + 1 : i;
		};

		void TokenisePowerShell(
			const std::string_view line,
			State& state,
			Emitter& out)
		{
			const size_t size = line.size();
			size_t i = 0;

			if (state.mode == Mode::HereDouble || state.mode == Mode::HereSingle)
			{
				const char mark = state.mode == Mode::HereDouble ? '"' : '\'';

				if (size < prefix_length || line[0] != mark || line[1] != '@')
				{
					out.Add(0, size, Token::String);

					return;
				};

				out.Add(0, prefix_length, Token::String);
				state.mode = Mode::None;
				i = prefix_length;
			}
			else if (state.mode == Mode::BlockComment)
			{
				const size_t end = FindEnd(line, 0, powershell_block_close);

				if (end == npos)
				{
					out.Add(0, size, Token::Comment);

					return;
				};

				out.Add(0, end, Token::Comment);
				state.mode = Mode::None;
				i = end;
			};

			while (i < size)
			{
				const char c = line[i];
				const char next = i + 1 < size ? line[i + 1] : '\0';
				const bool afterBlank = i == 0 || IsBlank(line[i - 1]) || line[i - 1] == '(';
				bool closed = false;

				if (IsBlank(c))
				{
					++i;

					continue;
				};

				if (c == '#')
				{
					out.Add(i, size, Token::Comment);

					return;
				};

				if (c == '<' && next == '#')
				{
					const size_t end = FindEnd(line, i + prefix_length, powershell_block_close);

					out.Add(i, end == npos ? size : end, Token::Comment);

					if (end == npos)
					{
						state.mode = Mode::BlockComment;

						return;
					};

					i = end;

					continue;
				};

				if (c == '@' && (next == '"' || next == '\'') && SkipBlanks(line, i + prefix_length) >= size)
				{
					out.Add(i, size, Token::String);
					state.mode = next == '"' ? Mode::HereDouble : Mode::HereSingle;

					return;
				};

				if (c == '"' || c == '\'')
				{
					const size_t end = ScanBody(line, i + 1, c, c == '"' ? '`' : '\0', true, closed);

					out.Add(i, end, Token::String);
					i = end;

					continue;
				};

				if (c == '$')
				{
					const size_t end = ScanPowerShellVariable(line, i);

					if (end > i)
					{
						out.Add(i, end, Token::Variable);
						i = end;

						continue;
					};
				};

				if (c == '[')
				{
					const size_t end = ScanPowerShellType(line, i);

					if (end > i)
					{
						out.Add(i, end, Token::Type);
						i = end;

						continue;
					};
				};

				if (c == '-' && IsAlpha(next) && afterBlank)
				{
					const size_t end = ScanWord(line, i + 1);

					out.Add(i, end, HasNoCase(powershell_operators, line.substr(i + 1, end - i - 1)) ? Token::Keyword : Token::Attribute);
					i = end;

					continue;
				};

				if (StartsNumber(line, i))
				{
					const size_t end = ScanNumber(line, i, 0);

					out.Add(i, end, Token::Number);
					i = end;

					continue;
				};

				if (IsIdentStart(c))
				{
					size_t end = ScanWord(line, i);
					const std::string_view word = line.substr(i, end - i);
					Token token = Token::Plain;

					if (HasNoCase(powershell_keywords, word))
						token = Token::Keyword;
					else if (end + 1 < size && line[end] == '-' && IsAlpha(line[end + 1]) && word.size() > 1)
					{
						end = ScanWord(line, end + 1);
						token = Token::Function;
					}
					else if (FollowedByParen(line, end, false))
						token = Token::Function;

					out.Add(i, end, token);
					i = end;

					continue;
				};

				++i;
			};
		};

		#pragma endregion

		#pragma region Bash

		size_t ScanBashVariable(
			const std::string_view line,
			const size_t i)
		{
			if (i + 1 >= line.size())
				return i;

			const char next = line[i + 1];

			if (next == '{')
			{
				const size_t close = line.find('}', i + 1);

				return close == npos ? line.size() : close + 1;
			};

			if (IsIdentStart(next))
				return ScanWord(line, i + 1);

			if (IsDigit(next) || bash_special_variables.find(next) != npos)
				return i + prefix_length;

			return i;
		};

		void TokeniseBash(
			const std::string_view line,
			State& state,
			Emitter& out)
		{
			const size_t size = line.size();
			size_t i = 0;

			if (state.mode == Mode::Heredoc)
			{
				std::string_view body = line;

				if (state.stripTabs)
					body.remove_prefix(std::min(body.find_first_not_of('\t'), body.size()));

				out.Add(0, size, Token::String);

				if (body == state.terminator)
				{
					state = State { };
				};

				return;
			};

			while (i < size)
			{
				const char c = line[i];
				const char next = i + 1 < size ? line[i + 1] : '\0';
				bool closed = false;

				if (IsBlank(c))
				{
					++i;

					continue;
				};

				if (c == '#' && (i == 0 || bash_comment_before.find(line[i - 1]) != npos))
				{
					out.Add(i, size, Token::Comment);

					return;
				};

				if (c == '<' && next == '<')
				{
					size_t j = i + prefix_length;

					if (j < size && line[j] == '<')
					{
						i = j + 1;

						continue;
					};

					const bool strip = j < size && line[j] == '-';

					if (strip)
						++j;

					j = SkipBlanks(line, j);

					if (j < size && (line[j] == '\'' || line[j] == '"'))
						++j;

					const size_t end = ScanWord(line, j);

					if (end > j && IsIdentStart(line[j]))
					{
						state.mode = Mode::Heredoc;
						state.stripTabs = strip;
						state.terminator = std::string(line.substr(j, end - j));
					};

					i += prefix_length;

					continue;
				};

				if (c == '"' || c == '\'')
				{
					const size_t end = ScanBody(line, i + 1, c, c == '"' ? '\\' : '\0', false, closed);

					out.Add(i, end, Token::String);
					i = end;

					continue;
				};

				if (c == '$')
				{
					const size_t end = ScanBashVariable(line, i);

					if (end > i)
					{
						out.Add(i, end, Token::Variable);
						i = end;

						continue;
					};
				};

				if (IsDigit(c))
				{
					const size_t end = ScanNumber(line, i, 0);

					out.Add(i, end, Token::Number);
					i = end;

					continue;
				};

				if (IsIdentStart(c))
				{
					const size_t end = ScanWordWith(line, i, bash_word_extras);
					const std::string_view word = line.substr(i, end - i);
					Token token = Token::Plain;

					if (Has(bash_keywords, word))
						token = Token::Keyword;
					else if (FollowedByParen(line, end, false))
						token = Token::Function;

					out.Add(i, end, token);
					i = end;

					continue;
				};

				++i;
			};
		};

		#pragma endregion

		#pragma region Data and build files

		void TokeniseJson(
			const std::string_view line,
			State& state,
			Emitter& out)
		{
			const size_t size = line.size();
			size_t i = 0;

			if (state.mode == Mode::BlockComment)
			{
				const size_t end = FindEnd(line, 0, block_close);

				if (end == npos)
				{
					out.Add(0, size, Token::Comment);

					return;
				};

				out.Add(0, end, Token::Comment);
				state.mode = Mode::None;
				i = end;
			};

			while (i < size)
			{
				const char c = line[i];
				const char next = i + 1 < size ? line[i + 1] : '\0';
				bool closed = false;

				if (c == '/' && next == '/')
				{
					out.Add(i, size, Token::Comment);

					return;
				};

				if (c == '/' && next == '*')
				{
					const size_t end = FindEnd(line, i + prefix_length, block_close);

					out.Add(i, end == npos ? size : end, Token::Comment);

					if (end == npos)
					{
						state.mode = Mode::BlockComment;

						return;
					};

					i = end;

					continue;
				};

				if (c == '"')
				{
					const size_t end = ScanBody(line, i + 1, '"', '\\', false, closed);
					const size_t after = SkipBlanks(line, end);

					out.Add(i, end, after < size && line[after] == ':' ? Token::Attribute : Token::String);
					i = end;

					continue;
				};

				if (IsDigit(c) || (c == '-' && IsDigit(next)))
				{
					const size_t end = ScanNumber(line, c == '-' ? i + 1 : i, 0);

					out.Add(i, end, Token::Number);
					i = end;

					continue;
				};

				if (IsIdentStart(c))
				{
					const size_t end = ScanWord(line, i);

					out.Add(i, end, Has(json_keywords, line.substr(i, end - i)) ? Token::Keyword : Token::Plain);
					i = end;

					continue;
				};

				++i;
			};
		};

		size_t FindVariableEnd(
			const std::string_view line,
			const size_t from)
		{
			size_t depth = 0;

			for (size_t i = from + 1; i < line.size(); ++i)
			{
				if (line[i] == '{')
					++depth;
				else if (line[i] == '}' && --depth == 0)
					return i + 1;
			};

			return line.size();
		};

		size_t TokeniseCMakeString(
			const std::string_view line,
			const size_t from,
			Emitter& out)
		{
			size_t segment = from;
			size_t i = from + 1;

			while (i < line.size())
			{
				const char c = line[i];

				if (c == '\\')
					i += 2;
				else if (c == '"')
				{
					out.Add(segment, i + 1, Token::String);

					return i + 1;
				}
				else if (c == '$' && i + 1 < line.size() && line[i + 1] == '{')
				{
					const size_t end = FindVariableEnd(line, i);

					out.Add(segment, i, Token::String);
					out.Add(i, end, Token::Variable);
					segment = end;
					i = end;
				}
				else
					++i;
			};

			out.Add(segment, line.size(), Token::String);

			return line.size();
		};

		bool IsAllCaps(const std::string_view word)
		{
			return word.size() > 1
				&& std::ranges::any_of(word, IsUpper)
				&& std::ranges::all_of(word, [](const char c)
				{
					return IsUpper(c) || IsDigit(c) || c == '_';
				});
		};

		void TokeniseCMake(
			const std::string_view line,
			State& state,
			Emitter& out)
		{
			const size_t size = line.size();
			size_t i = 0;

			if (state.mode == Mode::BlockComment)
			{
				const size_t end = FindBracketClose(line, 0, state.depth);

				if (end == npos)
				{
					out.Add(0, size, Token::Comment);

					return;
				};

				out.Add(0, end, Token::Comment);
				state.mode = Mode::None;
				i = end;
			};

			while (i < size)
			{
				const char c = line[i];

				if (c == '#')
				{
					const size_t level = CountRun(line, i + prefix_length, '=');
					const size_t open = i + prefix_length + level;

					if (i + 1 < size && line[i + 1] == '[' && open < size && line[open] == '[')
					{
						const size_t end = FindBracketClose(line, open + 1, level);

						out.Add(i, end == npos ? size : end, Token::Comment);

						if (end == npos)
						{
							state.mode = Mode::BlockComment;
							state.depth = (uint32_t)level;

							return;
						};

						i = end;

						continue;
					};

					out.Add(i, size, Token::Comment);

					return;
				};

				if (c == '"')
				{
					i = TokeniseCMakeString(line, i, out);

					continue;
				};

				if (c == '$' && i + 1 < size && line[i + 1] == '{')
				{
					const size_t end = FindVariableEnd(line, i);

					out.Add(i, end, Token::Variable);
					i = end;

					continue;
				};

				if (IsDigit(c))
				{
					const size_t end = ScanNumber(line, i, 0);

					out.Add(i, end, Token::Number);
					i = end;

					continue;
				};

				if (IsIdentStart(c))
				{
					const size_t end = ScanWordWith(line, i, cmake_word_extras);
					const std::string_view word = line.substr(i, end - i);
					Token token = Token::Plain;

					if (FollowedByParen(line, end, true))
						token = Token::Function;
					else if (IsAllCaps(word))
						token = Token::Keyword;

					out.Add(i, end, token);
					i = end;

					continue;
				};

				++i;
			};
		};

		#pragma endregion

		#pragma region Markup

		bool IsFenceStart(
			const std::string_view line,
			const size_t i)
		{
			return line.size() >= i + fence_length
				&& (line.substr(i, fence_length) == "```" || line.substr(i, fence_length) == "~~~");
		};

		// The end of a list marker at i, or i when there is none.
		size_t ListMarkerEnd(
			const std::string_view line,
			const size_t i)
		{
			if (i >= line.size())
				return i;

			size_t end = i + 1;

			if (IsDigit(line[i]))
			{
				end = i;

				while (end < line.size() && IsDigit(line[end]))
					++end;

				if (end >= line.size() || (line[end] != '.' && line[end] != ')'))
					return i;

				++end;
			}
			else if (line[i] != '-' && line[i] != '*' && line[i] != '+')
				return i;

			return end >= line.size() || IsBlank(line[end]) ? end : i;
		};

		void TokeniseMarkdown(
			const std::string_view line,
			Emitter& out)
		{
			const size_t size = line.size();
			size_t i = SkipBlanks(line, 0);

			if (IsFenceStart(line, i))
			{
				out.Add(0, size, Token::String);

				return;
			};

			const size_t hashes = CountRun(line, i, '#');

			if (i <= max_heading_indent && hashes > 0 && hashes <= max_heading_level && (i + hashes >= size || IsBlank(line[i + hashes])))
			{
				out.Add(0, size, Token::Heading);

				return;
			};

			while (i < size && line[i] == '>')
			{
				out.Add(i, i + 1, Token::Keyword);
				i = SkipBlanks(line, i + 1);
			};

			const size_t marker = ListMarkerEnd(line, i);

			if (marker > i)
			{
				out.Add(i, marker, Token::Keyword);
				i = marker;
			};

			while (i < size)
			{
				if (line[i] != '`')
				{
					++i;

					continue;
				};

				const size_t run = CountRun(line, i, '`');
				size_t search = i + run;
				size_t found = npos;

				while (search < size)
				{
					if (line[search] != '`')
					{
						++search;

						continue;
					};

					const size_t closing = CountRun(line, search, '`');

					if (closing == run)
					{
						found = search + closing;

						break;
					};

					search += closing;
				};

				if (found == npos)
					i += run;
				else
				{
					out.Add(i, found, Token::String);
					i = found;
				};
			};
		};

		void TokeniseHtml(
			const std::string_view line,
			State& state,
			Emitter& out)
		{
			const size_t size = line.size();
			size_t i = 0;

			if (state.mode == Mode::HtmlComment)
			{
				const size_t end = FindEnd(line, 0, html_comment_close);

				if (end == npos)
				{
					out.Add(0, size, Token::Comment);

					return;
				};

				out.Add(0, end, Token::Comment);
				state.mode = Mode::None;
				i = end;
			}
			else if (state.quote != 0)
			{
				bool closed = false;
				const size_t end = ScanBody(line, 0, state.quote, 0, false, closed);

				out.Add(0, end, Token::String);

				if (!closed)
					return;

				state.quote = 0;
				i = end;
			};

			while (i < size)
			{
				const char c = line[i];

				if (!state.inTag)
				{
					if (c == '<')
					{
						if (line.substr(i, html_comment_open.size()) == html_comment_open)
						{
							const size_t end = FindEnd(line, i + html_comment_open.size(), html_comment_close);

							out.Add(i, end == npos ? size : end, Token::Comment);

							if (end == npos)
							{
								state.mode = Mode::HtmlComment;

								return;
							};

							i = end;

							continue;
						};

						size_t nameBegin = i + 1;

						if (nameBegin < size && line[nameBegin] == '/')
							++nameBegin;

						if (nameBegin < size && (line[nameBegin] == '!' || line[nameBegin] == '?'))
							++nameBegin;

						const size_t nameEnd = ScanWordWith(line, nameBegin, "-:.");

						if (nameEnd > nameBegin)
						{
							out.Add(nameBegin, nameEnd, Token::Tag);
							state.inTag = true;
							i = nameEnd;

							continue;
						};
					}
					else if (c == '&')
					{
						size_t end = i + 1;

						while (end < size && (IsAlnum(line[end]) || line[end] == '#'))
							++end;

						if (end > i + 1 && end < size && line[end] == ';')
						{
							out.Add(i, end + 1, Token::Number);
							i = end + 1;

							continue;
						};
					};

					++i;

					continue;
				};

				if (c == '>')
				{
					state.inTag = false;
					++i;
				}
				else if (c == '"' || c == '\'')
				{
					bool closed = false;
					const size_t end = ScanBody(line, i + 1, c, 0, false, closed);

					out.Add(i, end, Token::String);

					if (!closed)
					{
						state.quote = c;

						return;
					};

					i = end;
				}
				else if (IsIdentStart(c) || c == '@' || c == ':')
				{
					const size_t end = ScanWordWith(line, i + 1, "-:.@");

					out.Add(i, end, Token::Attribute);
					i = end;
				}
				else
					++i;
			};
		};

		#pragma endregion

		#pragma region Css

		bool IsCssWordStart(
			const std::string_view line,
			const size_t i)
		{
			return IsIdentStart(line[i])
				|| (line[i] == '-' && i + 1 < line.size() && (IsIdentStart(line[i + 1]) || line[i + 1] == '-'));
		};

		// Whether what follows a colon runs to a semicolon or the end of the block before any brace opens, so the line is a declaration.
		bool IsDeclaration(
			const std::string_view line,
			const size_t from)
		{
			for (size_t i = from; i < line.size(); ++i)
			{
				if (line[i] == '{')
					return false;

				if (line[i] == ';' || line[i] == '}')
					return true;
			};

			return true;
		};

		void TokeniseCss(
			const std::string_view line,
			State& state,
			Emitter& out)
		{
			const size_t size = line.size();
			size_t i = 0;
			bool atRule = false;

			if (state.mode == Mode::BlockComment)
			{
				const size_t end = FindEnd(line, 0, block_close);

				if (end == npos)
				{
					out.Add(0, size, Token::Comment);

					return;
				};

				out.Add(0, end, Token::Comment);
				state.mode = Mode::None;
				i = end;
			};

			while (i < size)
			{
				const char c = line[i];
				const char next = i + 1 < size ? line[i + 1] : '\0';
				const char afterNext = i + prefix_length < size ? line[i + prefix_length] : '\0';
				bool closed = false;

				if (IsBlank(c))
				{
					++i;

					continue;
				};

				if (c == '/' && next == '*')
				{
					const size_t end = FindEnd(line, i + prefix_length, block_close);

					out.Add(i, end == npos ? size : end, Token::Comment);

					if (end == npos)
					{
						state.mode = Mode::BlockComment;

						return;
					};

					i = end;

					continue;
				};

				if (c == '"' || c == '\'')
				{
					const size_t end = ScanBody(line, i + 1, c, '\\', false, closed);

					out.Add(i, end, Token::String);
					i = end;

					continue;
				};

				if (c == '{' || c == '}' || c == ';')
				{
					if (c == '{')
						++state.depth;
					else if (c == '}' && state.depth > 0)
						--state.depth;

					state.inValue = false;
					atRule = false;
					++i;

					continue;
				};

				if (c == '@')
				{
					const size_t end = ScanWordWith(line, i + 1, "-");

					if (end > i + 1)
					{
						out.Add(i, end, Token::Keyword);
						atRule = true;
						i = end;

						continue;
					};
				};

				if (c == '!')
				{
					const size_t end = ScanWord(line, i + 1);

					if (line.substr(i + 1, end - i - 1) == important_word)
					{
						out.Add(i, end, Token::Keyword);
						i = end;

						continue;
					};
				};

				if (state.inValue || atRule)
				{
					if (c == '#' && i + 1 < size && IsAlnum(next))
					{
						size_t end = i + 1;

						while (end < size && IsAlnum(line[end]))
							++end;

						out.Add(i, end, Token::Number);
						i = end;

						continue;
					};

					if (StartsNumber(line, i)
						|| ((c == '-' || c == '+') && (IsDigit(next) || (next == '.' && IsDigit(afterNext)))))
					{
						size_t end = ScanNumber(line, IsDigit(c) || c == '.' ? i : i + 1, 0);

						if (end < size && line[end] == '%')
							++end;

						out.Add(i, end, Token::Number);
						i = end;

						continue;
					};

					if (IsCssWordStart(line, i))
					{
						const size_t end = ScanWordWith(line, i + 1, "-");

						if (end < size && line[end] == '(')
							out.Add(i, end, Token::Function);

						i = end;

						continue;
					};

					++i;

					continue;
				};

				if (state.depth > 0 && IsCssWordStart(line, i))
				{
					const size_t end = ScanWordWith(line, i + 1, "-");
					const size_t colon = SkipBlanks(line, end);

					if (colon < size && line[colon] == ':' && IsDeclaration(line, colon + 1))
					{
						out.Add(i, end, Token::Attribute);
						state.inValue = true;
						i = colon + 1;

						continue;
					};
				};

				if (IsIdentChar(c) || css_selector_extras.find(c) != npos)
				{
					const size_t end = ScanWordWith(line, i + 1, css_selector_extras);

					out.Add(i, end, Token::Tag);
					i = end;

					continue;
				};

				++i;
			};
		};

		#pragma endregion

		#pragma region Diff

		bool StartsWith(
			const std::string_view line,
			const std::string_view prefix)
		{
			return line.substr(0, prefix.size()) == prefix;
		};

		void TokeniseDiff(
			const std::string_view line,
			Emitter& out)
		{
			Token token = Token::Plain;

			if (StartsWith(line, diff_header_plus) || StartsWith(line, diff_header_minus) || StartsWith(line, diff_hunk)
				|| StartsWith(line, diff_command) || StartsWith(line, diff_index))
				token = Token::Heading;
			else if (line[0] == '+')
				token = Token::Added;
			else if (line[0] == '-')
				token = Token::Removed;

			out.Add(0, line.size(), token);
		};

		#pragma endregion

		struct Alias
		{
			std::string_view name;
			Language language;
		};

		constexpr std::array aliases
		{
			Alias { "cpp", Language::Cpp }, Alias { "c++", Language::Cpp }, Alias { "cxx", Language::Cpp }, Alias { "cc", Language::Cpp },
			Alias { "hpp", Language::Cpp }, Alias { "hxx", Language::Cpp }, Alias { "h++", Language::Cpp }, Alias { "hh", Language::Cpp },
			Alias { "c", Language::C }, Alias { "h", Language::C },
			Alias { "cs", Language::CSharp }, Alias { "csharp", Language::CSharp }, Alias { "c#", Language::CSharp },
			Alias { "rust", Language::Rust }, Alias { "rs", Language::Rust },
			Alias { "python", Language::Python }, Alias { "py", Language::Python }, Alias { "py3", Language::Python }, Alias { "python3", Language::Python },
			Alias { "powershell", Language::PowerShell }, Alias { "ps1", Language::PowerShell }, Alias { "psm1", Language::PowerShell },
			Alias { "pwsh", Language::PowerShell }, Alias { "ps", Language::PowerShell },
			Alias { "bash", Language::Bash }, Alias { "sh", Language::Bash }, Alias { "shell", Language::Bash }, Alias { "zsh", Language::Bash },
			Alias { "console", Language::Bash }, Alias { "shellscript", Language::Bash },
			Alias { "javascript", Language::JavaScript }, Alias { "js", Language::JavaScript }, Alias { "jsx", Language::JavaScript },
			Alias { "mjs", Language::JavaScript }, Alias { "cjs", Language::JavaScript }, Alias { "node", Language::JavaScript },
			Alias { "typescript", Language::TypeScript }, Alias { "ts", Language::TypeScript }, Alias { "tsx", Language::TypeScript },
			Alias { "json", Language::Json }, Alias { "jsonc", Language::Json }, Alias { "json5", Language::Json },
			Alias { "cmake", Language::CMake }, Alias { "cmakelists", Language::CMake },
			Alias { "markdown", Language::Markdown }, Alias { "md", Language::Markdown },
			Alias { "html", Language::Html }, Alias { "htm", Language::Html }, Alias { "xml", Language::Html }, Alias { "svg", Language::Html },
			Alias { "xhtml", Language::Html },
			Alias { "css", Language::Css }, Alias { "scss", Language::Css }, Alias { "less", Language::Css },
			Alias { "diff", Language::Diff }, Alias { "patch", Language::Diff }, Alias { "udiff", Language::Diff },
		};
	};


	Language LanguageOf(const std::string_view tag)
	{
		const std::string trimmed = Text::Trim(tag);
		std::string_view word = std::string_view(trimmed).substr(0, trimmed.find_first_of(tag_separators));

		while (!word.empty() && (word.front() == '{' || word.front() == '.'))
			word.remove_prefix(1);

		while (!word.empty() && word.back() == '}')
			word.remove_suffix(1);

		const std::string lowered = Text::Lower(word);

		for (const Alias& alias : aliases)
			if (alias.name == lowered)
				return alias.language;

		return Language::Plain;
	};

	std::string_view NameOf(const Language language)
	{
		switch (language)
		{
		case Language::Cpp: return "C++";
		case Language::C: return "C";
		case Language::CSharp: return "C#";
		case Language::Rust: return "Rust";
		case Language::Python: return "Python";
		case Language::PowerShell: return "PowerShell";
		case Language::Bash: return "Bash";
		case Language::JavaScript: return "JavaScript";
		case Language::TypeScript: return "TypeScript";
		case Language::Json: return "JSON";
		case Language::CMake: return "CMake";
		case Language::Markdown: return "Markdown";
		case Language::Html: return "HTML";
		case Language::Css: return "CSS";
		case Language::Diff: return "Diff";
		case Language::Plain: break;
		};

		return { };
	};

	std::string_view LabelOf(const std::string_view tag)
	{
		const std::string_view name = NameOf(LanguageOf(tag));

		return name.empty() ? tag : name;
	};

	std::vector<Span> Tokenise(
		const Language language,
		const std::string_view line,
		State& state)
	{
		std::vector<Span> spans;

		if (line.empty())
			return spans;

		Emitter out(spans);

		switch (language)
		{
		case Language::Cpp: TokeniseCFamily(cpp_rules, line, state, out); break;
		case Language::C: TokeniseCFamily(c_rules, line, state, out); break;
		case Language::CSharp: TokeniseCFamily(csharp_rules, line, state, out); break;
		case Language::Rust: TokeniseCFamily(rust_rules, line, state, out); break;
		case Language::JavaScript: TokeniseCFamily(javascript_rules, line, state, out); break;
		case Language::TypeScript: TokeniseCFamily(typescript_rules, line, state, out); break;
		case Language::Python: TokenisePython(line, state, out); break;
		case Language::PowerShell: TokenisePowerShell(line, state, out); break;
		case Language::Bash: TokeniseBash(line, state, out); break;
		case Language::Json: TokeniseJson(line, state, out); break;
		case Language::CMake: TokeniseCMake(line, state, out); break;
		case Language::Markdown: TokeniseMarkdown(line, out); break;
		case Language::Html: TokeniseHtml(line, state, out); break;
		case Language::Css: TokeniseCss(line, state, out); break;
		case Language::Diff: TokeniseDiff(line, out); break;
		case Language::Plain: break;
		};

		out.Finish(line.size());

		return spans;
	};
};
