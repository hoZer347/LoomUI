#pragma once

#include <cstdint>
#include <string>
#include <string_view>
#include <vector>


namespace Loom::CodeSyntax
{
	/**
	* Loom::CodeSyntax
	* - Line by line syntax tokeniser for fenced code blocks, no allocation per character
	*/

	enum class Language : uint8_t
	{
		Plain,
		Cpp,
		C,
		CSharp,
		Rust,
		Python,
		PowerShell,
		Bash,
		JavaScript,
		TypeScript,
		Json,
		CMake,
		Markdown,
		Html,
		Css,
		Diff,
	};

	enum class Token : uint8_t
	{
		Plain,
		Keyword,
		Type,
		String,
		Number,
		Comment,
		Preprocessor,
		Function,
		Variable,
		Tag,
		Attribute,
		Heading,
		Added,
		Removed,
	};

	// A byte range of a line and what it is.
	struct Span
	{
		uint32_t begin = 0;
		uint32_t end = 0;
		Token token = Token::Plain;

		bool operator==(const Span&) const = default;
	};

	// What a construct that runs past the end of a line is, so the next line can carry on in it.
	enum class Mode : uint8_t
	{
		None,
		BlockComment,
		Template,
		RawString,
		Verbatim,
		TripleDouble,
		TripleSingle,
		HereDouble,
		HereSingle,
		Heredoc,
		HtmlComment,
	};

	// What carries from one line to the next: an open block comment, string or heredoc and the like.
	struct State
	{
		Mode mode = Mode::None;
		uint32_t depth = 0;
		char quote = 0;
		bool inTag = false;
		bool inValue = false;
		bool continued = false;
		bool stripTabs = false;
		std::string terminator;

		bool operator==(const State&) const = default;
	};

	// The language a fence tag names, case-insensitive, Plain when unknown or empty.
	Language LanguageOf(std::string_view tag);

	// A short display name: "C++", "C", "C#", "Rust", "Python", "PowerShell", "Bash", "JavaScript", "TypeScript", "JSON", "CMake", "Markdown", "HTML", "CSS", "Diff"; empty for Plain.
	std::string_view NameOf(Language language);

	// What a frame's header shows for a fence tag: its language's name, the tag as written for one not known, nothing for none.
	std::string_view LabelOf(std::string_view tag);

	// One line (no line end) split into spans that cover it end to end in order, no gaps, no empty spans, adjacent spans of the same token merged.
	// An empty line gives no spans. state is read and updated so the next line continues it.
	std::vector<Span> Tokenise(
		Language language,
		std::string_view line,
		State& state);
};
