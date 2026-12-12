#include "doctest.h"

#include "CodeSyntax.h"

#include <string>
#include <string_view>
#include <vector>

using namespace Loom::CodeSyntax;

#pragma region Helpers

namespace
{
	// Whether spans cover the line end to end, in order, with none empty and no two alike side by side.
	bool Covers(
		const std::vector<Span>& spans,
		std::string_view line)
	{
		uint32_t at = 0;
		const Span* previous = nullptr;

		for (const Span& span : spans)
		{
			if (span.begin != at || span.end <= span.begin)
				return false;

			if (previous != nullptr && previous->token == span.token)
				return false;

			at = span.end;
			previous = &span;
		};

		return at == line.size();
	};

	// The token the spans give every byte of the first time part appears, Plain with a failed check when they differ.
	Token TokenIn(
		const std::vector<Span>& spans,
		std::string_view line,
		std::string_view part)
	{
		const size_t begin = line.find(part);

		REQUIRE(begin != std::string_view::npos);

		const size_t end = begin + part.size();
		Token found = Token::Plain;
		bool first = true;

		for (const Span& span : spans)
		{
			if (span.end <= begin || span.begin >= end)
				continue;

			if (!first && span.token != found)
			{
				FAIL_CHECK("\"" << std::string(part) << "\" is split across tokens");
				return Token::Plain;
			};

			found = span.token;
			first = false;
		};

		return found;
	};

	Token TokenOf(
		Language language,
		std::string_view line,
		std::string_view part)
	{
		State state;
		const std::vector<Span> spans = Tokenise(language, line, state);

		CHECK(Covers(spans, line));

		return TokenIn(spans, line, part);
	};

	// Tokenises lines one after another, carrying the state, and gives the token of part in the line at index.
	Token TokenOnLine(
		Language language,
		const std::vector<std::string_view>& lines,
		size_t index,
		std::string_view part)
	{
		State state;
		std::vector<Span> spans;

		for (size_t at = 0; at <= index; at++)
		{
			spans = Tokenise(language, lines[at], state);
			CHECK(Covers(spans, lines[at]));
		};

		return TokenIn(spans, lines[index], part);
	};
};

#pragma endregion

TEST_SUITE("Loom CodeSyntax")
{
	#pragma region Languages

	TEST_CASE("a fence tag names its language by any of its aliases, in any case")
	{
		CHECK(LanguageOf("cpp") == Language::Cpp);
		CHECK(LanguageOf("C++") == Language::Cpp);
		CHECK(LanguageOf("cxx") == Language::Cpp);
		CHECK(LanguageOf("hpp") == Language::Cpp);
		CHECK(LanguageOf("c") == Language::C);
		CHECK(LanguageOf("cs") == Language::CSharp);
		CHECK(LanguageOf("C#") == Language::CSharp);
		CHECK(LanguageOf("rs") == Language::Rust);
		CHECK(LanguageOf("Python") == Language::Python);
		CHECK(LanguageOf("py") == Language::Python);
		CHECK(LanguageOf("ps1") == Language::PowerShell);
		CHECK(LanguageOf("pwsh") == Language::PowerShell);
		CHECK(LanguageOf("sh") == Language::Bash);
		CHECK(LanguageOf("shell") == Language::Bash);
		CHECK(LanguageOf("bash") == Language::Bash);
		CHECK(LanguageOf("js") == Language::JavaScript);
		CHECK(LanguageOf("ts") == Language::TypeScript);
		CHECK(LanguageOf("tsx") == Language::TypeScript);
		CHECK(LanguageOf("JSON") == Language::Json);
		CHECK(LanguageOf("cmake") == Language::CMake);
		CHECK(LanguageOf("md") == Language::Markdown);
		CHECK(LanguageOf("html") == Language::Html);
		CHECK(LanguageOf("xml") == Language::Html);
		CHECK(LanguageOf("css") == Language::Css);
		CHECK(LanguageOf("diff") == Language::Diff);
		CHECK(LanguageOf("patch") == Language::Diff);
	};

	TEST_CASE("only the first word of a fence tag counts, without a leading brace or dot")
	{
		CHECK(LanguageOf("python title=\"x.py\"") == Language::Python);
		CHECK(LanguageOf("{.cpp}") == Language::Cpp);
		CHECK(LanguageOf("  rust ") == Language::Rust);
	};

	TEST_CASE("an empty or unknown fence tag is plain")
	{
		CHECK(LanguageOf("") == Language::Plain);
		CHECK(LanguageOf("klingon") == Language::Plain);
		CHECK(LanguageOf("cppx") == Language::Plain);
	};

	TEST_CASE("each language has a display name and plain has none")
	{
		CHECK(NameOf(Language::Cpp) == "C++");
		CHECK(NameOf(Language::CSharp) == "C#");
		CHECK(NameOf(Language::PowerShell) == "PowerShell");
		CHECK(NameOf(Language::Json) == "JSON");
		CHECK(NameOf(Language::Plain).empty());
	};

	TEST_CASE("a header shows a known tag's language name, an unknown tag as written, and nothing for no tag")
	{
		CHECK(LabelOf("cpp") == "C++");
		CHECK(LabelOf("PS1") == "PowerShell");
		CHECK(LabelOf("toml") == "toml");
		CHECK(LabelOf("").empty());
	};

	#pragma endregion

	#pragma region Spans

	TEST_CASE("an empty line has no spans")
	{
		State state;

		CHECK(Tokenise(Language::Cpp, "", state).empty());
		CHECK(Tokenise(Language::Plain, "", state).empty());
	};

	TEST_CASE("plain code is one plain span over the whole line")
	{
		State state;
		const std::vector<Span> spans = Tokenise(Language::Plain, "\tint x = 1; // not code", state);

		REQUIRE(spans.size() == 1);
		CHECK(spans[0] == Span{ 0, 23, Token::Plain });
	};

	TEST_CASE("spans cover every line of every language, tabs and UTF-8 included")
	{
		const std::vector<std::string_view> lines = {
			"\tconst auto caf\xC3\xA9 = \"\xE2\x82\xAC\"; // \xF0\x9F\x98\x80",
			"  if x: return f'{y}'  # done",
			"$x = Get-Item -Path 'a' # c",
			"echo \"$HOME\" | grep -c x",
			"{ \"key\": [1, 2.5e3, true, null] }",
			"<a href=\"x\">&amp;</a>",
			"a > b { color: #fff; margin: 0 2px; }",
			"@@ -1,2 +1,3 @@",
			"\t\t" };

		for (int language = 0; language <= (int)Language::Diff; language++)
			for (std::string_view line : lines)
			{
				State state;

				CAPTURE(language);
				CAPTURE(line);
				CHECK(Covers(Tokenise((Language)language, line, state), line));
			};
	};

	TEST_CASE("UTF-8 inside an identifier is never split from it")
	{
		CHECK(TokenOf(Language::Cpp, "int caf\xC3\xA9(void);", "caf\xC3\xA9") == Token::Function);
	};

	#pragma endregion

	#pragma region C family

	TEST_CASE("C++ marks keywords, types, functions, numbers, strings and comments")
	{
		const std::string_view line = "static uint32_t Count(const char* text) { return 0x1F + 'a' + \"s\\\"t\"; } // done";

		CHECK(TokenOf(Language::Cpp, line, "static") == Token::Keyword);
		CHECK(TokenOf(Language::Cpp, line, "return") == Token::Keyword);
		CHECK(TokenOf(Language::Cpp, line, "uint32_t") == Token::Type);
		CHECK(TokenOf(Language::Cpp, line, "char") == Token::Type);
		CHECK(TokenOf(Language::Cpp, line, "Count") == Token::Function);
		CHECK(TokenOf(Language::Cpp, line, "0x1F") == Token::Number);
		CHECK(TokenOf(Language::Cpp, line, "'a'") == Token::String);
		CHECK(TokenOf(Language::Cpp, line, "\"s\\\"t\"") == Token::String);
		CHECK(TokenOf(Language::Cpp, line, "// done") == Token::Comment);
		CHECK(TokenOf(Language::Cpp, line, "text") == Token::Plain);
	};

	TEST_CASE("C++ numbers take separators, exponents and suffixes")
	{
		CHECK(TokenOf(Language::Cpp, "x = 1'000'000ul;", "1'000'000ul") == Token::Number);
		CHECK(TokenOf(Language::Cpp, "x = 1.5e-3f;", "1.5e-3f") == Token::Number);
		CHECK(TokenOf(Language::Cpp, "x = 0b1010;", "0b1010") == Token::Number);
	};

	TEST_CASE("a C++ directive is preprocessor and its header is a string")
	{
		const std::string_view line = "#include <vector>";

		CHECK(TokenOf(Language::Cpp, line, "#include") == Token::Preprocessor);
		CHECK(TokenOf(Language::Cpp, line, "<vector>") == Token::String);
		CHECK(TokenOf(Language::Cpp, "  #define MAX 4 // most", "// most") == Token::Comment);
		CHECK(TokenOf(Language::C, "#pragma once", "#pragma once") == Token::Preprocessor);
	};

	TEST_CASE("a C++ block comment carries over lines until it closes")
	{
		const std::vector<std::string_view> lines = { "int a; /* one", "two", "three */ int b;" };

		CHECK(TokenOnLine(Language::Cpp, lines, 0, "/* one") == Token::Comment);
		CHECK(TokenOnLine(Language::Cpp, lines, 1, "two") == Token::Comment);
		CHECK(TokenOnLine(Language::Cpp, lines, 2, "three */") == Token::Comment);
		CHECK(TokenOnLine(Language::Cpp, lines, 2, "int") == Token::Type);
	};

	TEST_CASE("C# marks verbatim strings and capitalised types")
	{
		const std::string_view line = "public sealed class Thing : IThing { string p = @\"C:\\x\"; }";

		CHECK(TokenOf(Language::CSharp, line, "public") == Token::Keyword);
		CHECK(TokenOf(Language::CSharp, line, "class") == Token::Keyword);
		CHECK(TokenOf(Language::CSharp, line, "IThing") == Token::Type);
		CHECK(TokenOf(Language::CSharp, line, "@\"C:\\x\"") == Token::String);
	};

	TEST_CASE("Rust marks macros, attributes, lifetimes, raw strings and suffixed numbers")
	{
		CHECK(TokenOf(Language::Rust, "println!(\"{}\", x);", "println!") == Token::Function);
		CHECK(TokenOf(Language::Rust, "#[derive(Debug)]", "#[derive(Debug)]") == Token::Preprocessor);
		CHECK(TokenOf(Language::Rust, "fn f<'a>(s: &'a str) -> Vec<u8> {", "fn") == Token::Keyword);
		CHECK(TokenOf(Language::Rust, "fn f<'a>(s: &'a str) -> Vec<u8> {", "Vec") == Token::Type);
		CHECK(TokenOf(Language::Rust, "fn f<'a>(s: &'a str) -> Vec<u8> {", "u8") == Token::Type);
		CHECK(TokenOf(Language::Rust, "fn f<'a>(s: &'a str) {", "'a") == Token::Type);
		CHECK(TokenOf(Language::Rust, "let s = r#\"a \"b\"\"#;", "r#\"a \"b\"\"#") == Token::String);
		CHECK(TokenOf(Language::Rust, "let n = 1_000i32;", "1_000i32") == Token::Number);
	};

	TEST_CASE("JavaScript template strings run over lines")
	{
		const std::vector<std::string_view> lines = { "const s = `one", "two`; let n = 2;" };

		CHECK(TokenOnLine(Language::JavaScript, lines, 0, "const") == Token::Keyword);
		CHECK(TokenOnLine(Language::JavaScript, lines, 0, "`one") == Token::String);
		CHECK(TokenOnLine(Language::JavaScript, lines, 1, "two`") == Token::String);
		CHECK(TokenOnLine(Language::JavaScript, lines, 1, "let") == Token::Keyword);
		CHECK(TokenOnLine(Language::JavaScript, lines, 1, "2") == Token::Number);
	};

	TEST_CASE("TypeScript marks its own types and keywords")
	{
		const std::string_view line = "interface Box { size: number; name?: string }";

		CHECK(TokenOf(Language::TypeScript, line, "interface") == Token::Keyword);
		CHECK(TokenOf(Language::TypeScript, line, "Box") == Token::Type);
		CHECK(TokenOf(Language::TypeScript, line, "number") == Token::Type);
		CHECK(TokenOf(Language::TypeScript, line, "string") == Token::Type);
	};

	#pragma endregion

	#pragma region Scripts

	TEST_CASE("Python marks keywords, decorators, comments, prefixed strings and calls")
	{
		CHECK(TokenOf(Language::Python, "def main(): return None", "def") == Token::Keyword);
		CHECK(TokenOf(Language::Python, "def main(): return None", "None") == Token::Keyword);
		CHECK(TokenOf(Language::Python, "def main(): return None", "main") == Token::Function);
		CHECK(TokenOf(Language::Python, "@cache", "@cache") == Token::Preprocessor);
		CHECK(TokenOf(Language::Python, "x = f\"{y}\"  # note", "f\"{y}\"") == Token::String);
		CHECK(TokenOf(Language::Python, "x = f\"{y}\"  # note", "# note") == Token::Comment);
		CHECK(TokenOf(Language::Python, "x = rb'\\d'", "rb'\\d'") == Token::String);
	};

	TEST_CASE("a Python triple-quoted string carries over lines")
	{
		const std::vector<std::string_view> lines = { "s = \"\"\"one", "# not a comment", "end\"\"\" + x  # yes" };

		CHECK(TokenOnLine(Language::Python, lines, 1, "# not a comment") == Token::String);
		CHECK(TokenOnLine(Language::Python, lines, 2, "end\"\"\"") == Token::String);
		CHECK(TokenOnLine(Language::Python, lines, 2, "# yes") == Token::Comment);
	};

	TEST_CASE("PowerShell marks variables, cmdlets, parameters, types and keywords in any case")
	{
		const std::string_view line = "ForEach ($item in [int[]]$list) { Get-ChildItem -Path $item.Name }";

		CHECK(TokenOf(Language::PowerShell, line, "ForEach") == Token::Keyword);
		CHECK(TokenOf(Language::PowerShell, line, "$item") == Token::Variable);
		CHECK(TokenOf(Language::PowerShell, line, "Get-ChildItem") == Token::Function);
		CHECK(TokenOf(Language::PowerShell, line, "-Path") == Token::Attribute);
		CHECK(TokenOf(Language::PowerShell, line, "[int[]]") == Token::Type);
		CHECK(TokenOf(Language::PowerShell, "${env:Path} # x", "${env:Path}") == Token::Variable);
		CHECK(TokenOf(Language::PowerShell, "${env:Path} # x", "# x") == Token::Comment);
	};

	TEST_CASE("PowerShell block comments and here-strings carry over lines")
	{
		const std::vector<std::string_view> comment = { "<# one", "two #> $x" };

		CHECK(TokenOnLine(Language::PowerShell, comment, 1, "two #>") == Token::Comment);
		CHECK(TokenOnLine(Language::PowerShell, comment, 1, "$x") == Token::Variable);

		const std::vector<std::string_view> here = { "$s = @'", "# kept $text", "'@", "# after" };

		CHECK(TokenOnLine(Language::PowerShell, here, 1, "# kept $text") == Token::String);
		CHECK(TokenOnLine(Language::PowerShell, here, 3, "# after") == Token::Comment);
	};

	TEST_CASE("Bash marks keywords, variables, strings and comments but not a hash inside a word")
	{
		const std::string_view line = "if [ -n \"$HOME\" ]; then echo ${1} $#; fi # end";

		CHECK(TokenOf(Language::Bash, line, "if") == Token::Keyword);
		CHECK(TokenOf(Language::Bash, line, "then") == Token::Keyword);
		CHECK(TokenOf(Language::Bash, line, "fi") == Token::Keyword);
		CHECK(TokenOf(Language::Bash, line, "${1}") == Token::Variable);
		CHECK(TokenOf(Language::Bash, line, "$#") == Token::Variable);
		CHECK(TokenOf(Language::Bash, line, "# end") == Token::Comment);
		CHECK(TokenOf(Language::Bash, "echo a#b", "a#b") == Token::Plain);
	};

	TEST_CASE("a Bash heredoc body is a string until its terminator")
	{
		const std::vector<std::string_view> lines = { "cat <<'EOF'", "# body $x", "EOF", "# real" };

		CHECK(TokenOnLine(Language::Bash, lines, 1, "# body $x") == Token::String);
		CHECK(TokenOnLine(Language::Bash, lines, 3, "# real") == Token::Comment);
	};

	TEST_CASE("CMake marks commands, variables, keywords and bracket comments")
	{
		const std::string_view line = "target_link_libraries(${NAME} PUBLIC core) # link";

		CHECK(TokenOf(Language::CMake, line, "target_link_libraries") == Token::Function);
		CHECK(TokenOf(Language::CMake, line, "${NAME}") == Token::Variable);
		CHECK(TokenOf(Language::CMake, line, "PUBLIC") == Token::Keyword);
		CHECK(TokenOf(Language::CMake, line, "# link") == Token::Comment);

		const std::vector<std::string_view> lines = { "#[[ one", "two ]] set(x)" };

		CHECK(TokenOnLine(Language::CMake, lines, 1, "two ]]") == Token::Comment);
		CHECK(TokenOnLine(Language::CMake, lines, 1, "set") == Token::Function);
	};

	#pragma endregion

	#pragma region Data and markup

	TEST_CASE("JSON keys are attributes and values keep their own tokens")
	{
		const std::string_view line = "{ \"name\": \"x\", \"n\": -1.5e2, \"ok\": true, \"none\": null }";

		CHECK(TokenOf(Language::Json, line, "\"name\"") == Token::Attribute);
		CHECK(TokenOf(Language::Json, line, "\"x\"") == Token::String);
		CHECK(TokenOf(Language::Json, line, "1.5e2") == Token::Number);
		CHECK(TokenOf(Language::Json, line, "true") == Token::Keyword);
		CHECK(TokenOf(Language::Json, line, "null") == Token::Keyword);
	};

	TEST_CASE("Markdown headings, markers and code spans")
	{
		CHECK(TokenOf(Language::Markdown, "## Title", "## Title") == Token::Heading);
		CHECK(TokenOf(Language::Markdown, "- item `code`", "-") == Token::Keyword);
		CHECK(TokenOf(Language::Markdown, "- item `code`", "`code`") == Token::String);
	};

	TEST_CASE("HTML marks tags, attributes, values, entities and comments over lines")
	{
		const std::string_view line = "<a href=\"x\">&amp; text</a>";

		CHECK(TokenOf(Language::Html, line, "a") == Token::Tag);
		CHECK(TokenOf(Language::Html, line, "href") == Token::Attribute);
		CHECK(TokenOf(Language::Html, line, "\"x\"") == Token::String);
		CHECK(TokenOf(Language::Html, line, "&amp;") == Token::Number);
		CHECK(TokenOf(Language::Html, line, "text") == Token::Plain);

		const std::vector<std::string_view> lines = { "<!-- one", "two --> <b>" };

		CHECK(TokenOnLine(Language::Html, lines, 1, "two -->") == Token::Comment);
		CHECK(TokenOnLine(Language::Html, lines, 1, "b") == Token::Tag);
	};

	TEST_CASE("CSS marks selectors, properties, values, at-rules and comments")
	{
		const std::vector<std::string_view> lines = { "@media screen {", ".box > a {", "  color: #ff0000; /* red */", "  margin: 2px 1.5em;", "}" };

		CHECK(TokenOnLine(Language::Css, lines, 0, "@media") == Token::Keyword);
		CHECK(TokenOnLine(Language::Css, lines, 1, ".box") == Token::Tag);
		CHECK(TokenOnLine(Language::Css, lines, 2, "color") == Token::Attribute);
		CHECK(TokenOnLine(Language::Css, lines, 2, "#ff0000") == Token::Number);
		CHECK(TokenOnLine(Language::Css, lines, 2, "/* red */") == Token::Comment);
		CHECK(TokenOnLine(Language::Css, lines, 3, "margin") == Token::Attribute);
		CHECK(TokenOnLine(Language::Css, lines, 3, "2px") == Token::Number);
		CHECK(TokenOnLine(Language::Css, lines, 3, "1.5em") == Token::Number);
	};

	TEST_CASE("diff lines are added, removed, headings or plain as a whole")
	{
		CHECK(TokenOf(Language::Diff, "+added line", "+added line") == Token::Added);
		CHECK(TokenOf(Language::Diff, "-removed line", "-removed line") == Token::Removed);
		CHECK(TokenOf(Language::Diff, "@@ -1,2 +1,3 @@", "@@ -1,2 +1,3 @@") == Token::Heading);
		CHECK(TokenOf(Language::Diff, "+++ b/file.cpp", "+++ b/file.cpp") == Token::Heading);
		CHECK(TokenOf(Language::Diff, "--- a/file.cpp", "--- a/file.cpp") == Token::Heading);
		CHECK(TokenOf(Language::Diff, " context", " context") == Token::Plain);
	};

	#pragma endregion
};
