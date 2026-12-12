#include "doctest.h"

#include "Markdown.h"

#include <algorithm>
#include <ostream>
#include <string>
#include <string_view>
#include <vector>

using namespace Loom::Markdown;

#pragma region Helpers

namespace Loom::Markdown
{
	std::ostream& operator<<(
		std::ostream& stream,
		const Container& container)
	{
		return stream << "{" << static_cast<int>(container.kind) << ", " << container.number << ", " << container.checked << ", "
			<< container.marker << ", " << container.widest << "}";
	};

	std::ostream& operator<<(
		std::ostream& stream,
		const std::vector<Container>& containers)
	{
		for (const Container& container : containers)
			stream << container;

		return stream;
	};
};

namespace
{
	constexpr std::string_view line_end = "\n";

	// A stretch of text as the reader sees it: what shows, how it is marked and where it links.
	struct Span final
	{
		std::string text;
		Marks marks = Mark::none;
		std::string link;

		bool operator==(const Span&) const = default;
	};

	std::ostream& operator<<(
		std::ostream& stream,
		const Span& span)
	{
		return stream << "{\"" << span.text << "\", " << span.marks << ", \"" << span.link << "\"}";
	};

	using Spans = std::vector<Span>;

	std::ostream& operator<<(
		std::ostream& stream,
		const Spans& spans)
	{
		for (const Span& span : spans)
			stream << span;

		return stream;
	};

	// Runs merged wherever they look the same, so the tests do not depend on where md4c splits its text.
	Spans SpansOf(
		const Document& document,
		std::string_view text,
		const std::vector<Run>& runs)
	{
		Spans spans;

		for (const Run& run : runs)
		{
			const bool broken = (run.marks & Mark::lineBreak) != 0;
			const std::string shown(broken ? line_end : Shown(document, text, run));
			const std::string link(StringOf(document, run.link));

			if (!broken
				&& !spans.empty()
				&& spans.back().marks == run.marks
				&& spans.back().link == link)
				spans.back().text += shown;
			else
				spans.push_back({ shown, run.marks, link });
		};

		return spans;
	};

	std::string WordsOf(
		const Document& document,
		std::string_view text,
		const std::vector<Run>& runs)
	{
		std::string words;

		for (const Span& span : SpansOf(document, text, runs))
			words += span.text;

		return words;
	};

	std::string Trimmed(std::string_view text)
	{
		const size_t first = text.find_first_not_of(' ');

		if (first == std::string_view::npos)
			return { };

		return std::string(text.substr(first, text.find_last_not_of(' ') - first + 1));
	};

	// The one block text makes, as spans.
	Spans Only(std::string_view text)
	{
		const Document document = Parse(text);

		REQUIRE(document.blocks.size() == 1);

		return SpansOf(document, text, document.blocks[0].runs);
	};

	std::vector<std::string> CodeLines(
		const Document& document,
		std::string_view text,
		const Block& block)
	{
		std::vector<std::string> lines;

		for (const Run& run : block.runs)
		{
			CHECK(run.marks == Mark::fence);
			lines.emplace_back(Shown(document, text, run));
		};

		return lines;
	};

	bool HasLink(std::string_view text)
	{
		const Document document = Parse(text);

		return std::ranges::any_of(document.blocks, [](const Block& block)
		{
			return std::ranges::any_of(block.runs, [](const Run& run) { return run.link != 0; });
		});
	};

	size_t Count(
		const Document& document,
		BlockKind kind)
	{
		return (size_t)std::ranges::count(document.blocks, kind, &Block::kind);
	};

	using Paths = std::vector<std::string>;
};

#pragma endregion

TEST_SUITE("Loom Markdown")
{
	#pragma region Blocks

	TEST_CASE("plain words are one paragraph with no gap and nothing around it")
	{
		const std::string text = "one two";
		const Document document = Parse(text);

		REQUIRE(document.blocks.size() == 1);
		CHECK(document.blocks[0].kind == BlockKind::Paragraph);
		CHECK_FALSE(document.blocks[0].spaced);
		CHECK(document.blocks[0].containers.empty());
		CHECK(SpansOf(document, text, document.blocks[0].runs) == Spans{ { "one two" } });
	};

	TEST_CASE("empty text has no blocks")
	{
		CHECK(Parse("").blocks.empty());
		CHECK(Parse("\n\n  \n").blocks.empty());
	};

	TEST_CASE("blank lines part paragraphs, however many, and give the later one a gap")
	{
		const std::string text = "a\n\n\n\nb\n\n";
		const Document document = Parse(text);

		REQUIRE(document.blocks.size() == 2);
		CHECK_FALSE(document.blocks[0].spaced);
		CHECK(document.blocks[1].spaced);
		CHECK(WordsOf(document, text, document.blocks[1].runs) == "b");
	};

	TEST_CASE("headings take one to six hashes and a space, and lose their hashes")
	{
		const std::string text = "# A\n## B #\n###### C\n####### D\n#tag";
		const Document document = Parse(text);

		REQUIRE(document.blocks.size() == 4);

		for (size_t at = 0; at < 3; ++at)
		{
			CAPTURE(at);
			CHECK(document.blocks[at].kind == BlockKind::Heading);
		};

		CHECK(document.blocks[0].level == 1);
		CHECK(document.blocks[1].level == 2);
		CHECK(document.blocks[2].level == 6);
		CHECK(SpansOf(document, text, document.blocks[0].runs) == Spans{ { "A", Mark::heading } });
		CHECK(SpansOf(document, text, document.blocks[1].runs) == Spans{ { "B", Mark::heading } });
		CHECK(document.blocks[3].kind == BlockKind::Paragraph);
		CHECK(WordsOf(document, text, document.blocks[3].runs) == "####### D\n#tag");
	};

	TEST_CASE("an underline of equals or dashes makes the line above a heading")
	{
		const std::string text = "A\n===\n\nB\n---";
		const Document document = Parse(text);

		REQUIRE(document.blocks.size() == 2);
		CHECK(document.blocks[0].kind == BlockKind::Heading);
		CHECK(document.blocks[0].level == 1);
		CHECK(document.blocks[1].kind == BlockKind::Heading);
		CHECK(document.blocks[1].level == 2);
		CHECK(WordsOf(document, text, document.blocks[1].runs) == "B");
	};

	TEST_CASE("code in a heading keeps both marks")
	{
		CHECK(Only("# a `b`") == Spans{ { "a ", Mark::heading }, { "b", Mark::heading | Mark::code } });
	};

	TEST_CASE("three or more dashes, stars or underscores alone are a rule")
	{
		const std::string text = "a\n\n---\n\nb\n\n***\n\n___";
		const Document document = Parse(text);

		REQUIRE(document.blocks.size() == 5);
		CHECK(document.blocks[0].kind == BlockKind::Paragraph);
		CHECK(document.blocks[1].kind == BlockKind::Rule);
		CHECK(document.blocks[1].runs.empty());
		CHECK(document.blocks[2].kind == BlockKind::Paragraph);
		CHECK(document.blocks[3].kind == BlockKind::Rule);
		CHECK(document.blocks[4].kind == BlockKind::Rule);
	};

	#pragma endregion

	#pragma region Inline

	TEST_CASE("bold, italic, struck and code text lose their markers")
	{
		CHECK(Only("a **b** *c* ~~d~~ `e` ***f***") == Spans{
			{ "a " },
			{ "b", Mark::strong },
			{ " " },
			{ "c", Mark::emphasis },
			{ " " },
			{ "d", Mark::strike },
			{ " " },
			{ "e", Mark::code },
			{ " " },
			{ "f", Mark::strong | Mark::emphasis } });
	};

	TEST_CASE("underscores mark up too, but not inside a word")
	{
		CHECK(Only("__a__ _b_") == Spans{ { "a", Mark::strong }, { " " }, { "b", Mark::emphasis } });
		CHECK(Only("snake_case_name") == Spans{ { "snake_case_name" } });
	};

	TEST_CASE("a spaced asterisk is multiplication")
	{
		CHECK(Only("2 * 3 * 4") == Spans{ { "2 * 3 * 4" } });
	};

	TEST_CASE("marks nest")
	{
		CHECK(Only("**a *b* ~~c~~**") == Spans{
			{ "a ", Mark::strong },
			{ "b", Mark::strong | Mark::emphasis },
			{ " ", Mark::strong },
			{ "c", Mark::strong | Mark::strike } });
	};

	TEST_CASE("code keeps what would be markup as it is")
	{
		CHECK(Only("`**a** [b](https://b.com)`") == Spans{ { "**a** [b](https://b.com)", Mark::code } });
		CHECK(Only("`` a`b ``") == Spans{ { "a`b", Mark::code } });
	};

	TEST_CASE("a line end inside a paragraph breaks the line, and a hard break does too")
	{
		const Spans expected{ { "a" }, { "\n", Mark::lineBreak }, { "b" } };

		CHECK(Only("a\nb") == expected);
		CHECK(Only("a  \nb") == expected);
		CHECK(Only("a\\\nb") == expected);
	};

	TEST_CASE("carriage returns are not text")
	{
		CHECK(Only("a\r\nb") == Spans{ { "a" }, { "\n", Mark::lineBreak }, { "b" } });

		const std::string text = "a\r\n\r\nb";
		const Document document = Parse(text);

		REQUIRE(document.blocks.size() == 2);
		CHECK(WordsOf(document, text, document.blocks[0].runs) == "a");
	};

	TEST_CASE("an escaped character shows without its backslash and marks nothing up")
	{
		CHECK(Only("\\*a\\* \\# \\[b\\] \\`c\\` a\\\\b") == Spans{ { "*a* # [b] `c` a\\b" } });
	};

	TEST_CASE("a backslash before a letter stays")
	{
		CHECK(Only("C:\\Users\\a") == Spans{ { "C:\\Users\\a" } });
	};

	TEST_CASE("entities show what they stand for and unknown ones stay as written")
	{
		CHECK(Only("&amp; &lt; &gt; &quot; &copy; &#65; &#x42; &nbsp;. &bogus;") == Spans{
			{ "& < > \" \xC2\xA9 A B \xC2\xA0. &bogus;" } });
	};

	TEST_CASE("every HTML5 named entity is known, including those of two code points")
	{
		CHECK(Only("&rarr; &AElig; &zwnj; &NotEqualTilde;") == Spans{
			{ "\xE2\x86\x92 \xC3\x86 \xE2\x80\x8C \xE2\x89\x82\xCC\xB8" } });
	};

	TEST_CASE("an entity's run covers what was written, so selecting it copies the source")
	{
		const std::string text = "a &amp; b";
		const Document document = Parse(text);

		REQUIRE(document.blocks.size() == 1);

		const auto entity = std::ranges::find_if(document.blocks[0].runs, [](const Run& run) { return run.shown != 0; });

		REQUIRE(entity != document.blocks[0].runs.end());
		CHECK(text.substr(entity->begin, entity->end - entity->begin) == "&amp;");
		CHECK(Shown(document, text, *entity) == "&");
	};

	TEST_CASE("text runs point into the source in order")
	{
		const std::string text = "a **b** `c` *d* e";
		const Document document = Parse(text);

		REQUIRE(document.blocks.size() == 1);

		uint32_t last = 0;

		for (const Run& run : document.blocks[0].runs)
		{
			CHECK(run.begin >= last);
			CHECK(run.end >= run.begin);
			CHECK(run.end <= text.size());
			last = run.end;
		};
	};

	TEST_CASE("non-ASCII text stays whole")
	{
		CHECK(Only("Pok\xC3\xA9mon **\xE2\x9C\x93**") == Spans{ { "Pok\xC3\xA9mon " }, { "\xE2\x9C\x93", Mark::strong } });
	};

	#pragma endregion

	#pragma region Code

	TEST_CASE("a fence keeps its lines as they are, markers, blank lines and indents included")
	{
		const std::string text = "```cpp\n**a**\n\n  b\n```\nc";
		const Document document = Parse(text);

		REQUIRE(document.blocks.size() == 2);
		CHECK(document.blocks[0].kind == BlockKind::Code);
		CHECK(CodeLines(document, text, document.blocks[0]) == std::vector<std::string>{ "**a**", "", "  b" });
		CHECK(document.blocks[1].kind == BlockKind::Paragraph);
		CHECK(document.blocks[1].spaced);
		CHECK(WordsOf(document, text, document.blocks[1].runs) == "c");
	};

	TEST_CASE("each code line's run is its own source, without the line end")
	{
		const std::string text = "~~~\nab\r\ncd\n~~~";
		const Document document = Parse(text);

		REQUIRE(document.blocks.size() == 1);
		REQUIRE(document.blocks[0].runs.size() == 2);

		const Run& first = document.blocks[0].runs[0];

		CHECK(text.substr(first.begin, first.end - first.begin) == "ab");
		CHECK(first.shown == 0);
	};

	TEST_CASE("an unclosed fence runs to the end, as a reply streaming one in shows")
	{
		const std::string text = "a\n\n```\nb\nc";
		const Document document = Parse(text);

		REQUIRE(document.blocks.size() == 2);
		CHECK(document.blocks[1].kind == BlockKind::Code);
		CHECK(CodeLines(document, text, document.blocks[1]) == std::vector<std::string>{ "b", "c" });
	};

	TEST_CASE("a fence just opened is an empty code block")
	{
		const Document document = Parse("```py\n");

		REQUIRE(document.blocks.size() == 1);
		CHECK(document.blocks[0].kind == BlockKind::Code);
		CHECK(document.blocks[0].runs.empty());
	};

	TEST_CASE("a tab-indented code line is its own source, tabs included, not text shown in its place")
	{
		const std::string text = "```\n\tx\n  \ty\n\t\n```";
		const Document document = Parse(text);

		REQUIRE(document.blocks.size() == 1);
		REQUIRE(document.blocks[0].runs.size() == 3);

		for (const Run& run : document.blocks[0].runs)
			CHECK(run.shown == 0);

		CHECK(CodeLines(document, text, document.blocks[0]) == std::vector<std::string>{ "\tx", "  \ty", "\t" });
	};

	TEST_CASE("a blank code line sits on its own line of the source")
	{
		const std::string text = "x\n\n```\n\na\n\n\nb\n```";
		const Document document = Parse(text);

		REQUIRE(document.blocks.size() == 2);

		const std::vector<Run>& runs = document.blocks[1].runs;
		std::vector<size_t> begins;

		for (const Run& run : runs)
			begins.push_back(run.begin);

		CHECK(begins == std::vector<size_t>{ text.find("\n\na") + 1, text.find("a"), text.find("\n\n\nb") + 1, text.find("\n\nb") + 1, text.find("b") });
	};

	TEST_CASE("a code block keeps the language after its fence, and none without one")
	{
		const Document tagged = Parse("```c++ title\nx\n```\n\n~~~\ny\n~~~\n\n    z");

		REQUIRE(tagged.blocks.size() == 3);
		CHECK(StringOf(tagged, tagged.blocks[0].language) == "c++");
		CHECK(tagged.blocks[1].language == 0);
		CHECK(tagged.blocks[2].language == 0);
	};

	TEST_CASE("a code block's code is its lines joined by newlines, tabs and blank lines kept, with no fence or trailing newline")
	{
		const std::string text = "x\n\n```cpp\n\tint a;\n\n  b  \n```\n";
		const Document document = Parse(text);

		REQUIRE(document.blocks.size() == 2);
		CHECK(CodeOf(document, text, document.blocks[1]) == "\tint a;\n\n  b  ");
	};

	TEST_CASE("code from a source with CRLF line ends has no carriage returns")
	{
		const std::string text = "```\r\na\r\n\tb\r\n```\r\n";
		const Document document = Parse(text);

		REQUIRE(document.blocks.size() == 1);
		CHECK(CodeOf(document, text, document.blocks[0]) == "a\n\tb");
	};

	TEST_CASE("an unclosed fence's code is what has streamed in, and a fence just opened has none")
	{
		const std::string text = "```py\nprint(1)\nx = ";
		const Document open = Parse("```py\n");
		const Document document = Parse(text);

		CHECK(CodeOf(document, text, document.blocks.at(0)) == "print(1)\nx = ");
		CHECK(CodeOf(open, "```py\n", open.blocks.at(0)).empty());
	};

	TEST_CASE("code in a list item drops the item's indent")
	{
		const std::string text = "- item\n\n  ```\n  a\n    b\n  ```";
		const Document document = Parse(text);
		const auto code = std::ranges::find(document.blocks, BlockKind::Code, &Block::kind);

		REQUIRE(code != document.blocks.end());
		CHECK(CodeOf(document, text, *code) == "a\n  b");
	};

	TEST_CASE("four spaces in make an indented code block")
	{
		const std::string text = "    x = 1\n    y";
		const Document document = Parse(text);

		REQUIRE(document.blocks.size() == 1);
		CHECK(document.blocks[0].kind == BlockKind::Code);
		CHECK(CodeLines(document, text, document.blocks[0]) == std::vector<std::string>{ "x = 1", "y" });
	};

	#pragma endregion

	#pragma region Links

	TEST_CASE("a link in a bullet shows its label, non-ASCII included, and links to its URL")
	{
		const std::string text = "- [Pok\xC3\xA9mon Showdown formats.ts](https://raw.githubusercontent.com/smogon/pokemon-showdown/master/config/formats.ts)";

		CHECK(Only(text) == Spans{
			{ "Pok\xC3\xA9mon Showdown formats.ts", Mark::none, "https://raw.githubusercontent.com/smogon/pokemon-showdown/master/config/formats.ts" } });
	};

	TEST_CASE("a URL keeps its query string")
	{
		CHECK(Only("[post](https://www.smogon.com/forums/goto/post?id=9728723)") == Spans{
			{ "post", Mark::none, "https://www.smogon.com/forums/goto/post?id=9728723" } });
	};

	TEST_CASE("several links on one line each keep their own URL")
	{
		CHECK(Only("see [a](https://a.com) and [b](https://b.com/x#y).") == Spans{
			{ "see " },
			{ "a", Mark::none, "https://a.com" },
			{ " and " },
			{ "b", Mark::none, "https://b.com/x#y" },
			{ "." } });
	};

	TEST_CASE("links and marks combine either way round")
	{
		CHECK(Only("**[a](https://a.com)**") == Spans{ { "a", Mark::strong, "https://a.com" } });
		CHECK(Only("[**a** b](https://a.com)") == Spans{ { "a", Mark::strong, "https://a.com" }, { " b", Mark::none, "https://a.com" } });
		CHECK(Only("*see [a](https://a.com)*") == Spans{ { "see ", Mark::emphasis }, { "a", Mark::emphasis, "https://a.com" } });
	};

	TEST_CASE("a link in a heading or a quote keeps its block's look")
	{
		CHECK(Only("## [a](https://a.com)") == Spans{ { "a", Mark::heading, "https://a.com" } });
		CHECK(Only("> [a](https://a.com)") == Spans{ { "a", Mark::none, "https://a.com" } });
	};

	TEST_CASE("a destination is read the way CommonMark reads it")
	{
		CHECK(Only("[a](https://a.com \"Title\")") == Spans{ { "a", Mark::none, "https://a.com" } });
		CHECK(Only("[a](<https://a.com/x y>)") == Spans{ { "a", Mark::none, "https://a.com/x y" } });
		CHECK(Only("[a](https://en.wikipedia.org/wiki/A_(b))") == Spans{ { "a", Mark::none, "https://en.wikipedia.org/wiki/A_(b)" } });
		CHECK(Only("[a](https://a.com/?x=1&amp;y=2)") == Spans{ { "a", Mark::none, "https://a.com/?x=1&y=2" } });
		CHECK(Only("[a](https://a.com/\\_x)") == Spans{ { "a", Mark::none, "https://a.com/_x" } });
	};

	TEST_CASE("a reference link finds its definition, which shows nothing")
	{
		const std::string text = "[a][r]\n\n[r]: https://a.com";
		const Document document = Parse(text);

		REQUIRE(document.blocks.size() == 1);
		CHECK(SpansOf(document, text, document.blocks[0].runs) == Spans{ { "a", Mark::none, "https://a.com" } });
	};

	TEST_CASE("links in code spans and fences stay literal")
	{
		CHECK(Only("`[a](https://a.com)` `https://b.com`") == Spans{
			{ "[a](https://a.com)", Mark::code },
			{ " " },
			{ "https://b.com", Mark::code } });

		const std::string text = "```\n[a](https://a.com)\nhttps://b.com <https://c.com>\n```";
		const Document document = Parse(text);

		REQUIRE(document.blocks.size() == 1);
		CHECK(CodeLines(document, text, document.blocks[0]) == std::vector<std::string>{ "[a](https://a.com)", "https://b.com <https://c.com>" });
		CHECK_FALSE(HasLink(text));
	};

	TEST_CASE("an autolink shows its URL without the angle brackets")
	{
		CHECK(Only("at <https://a.com/x?y=1> now") == Spans{
			{ "at " },
			{ "https://a.com/x?y=1", Mark::none, "https://a.com/x?y=1" },
			{ " now" } });
	};

	TEST_CASE("an autolink of another scheme still shows as a link, for the view to refuse")
	{
		CHECK(Only("<javascript:alert(1)>") == Spans{ { "javascript:alert(1)", Mark::none, "javascript:alert(1)" } });
	};

	TEST_CASE("a bare URL links to itself, without the punctuation that ends its sentence")
	{
		CHECK(Only("go to https://example.com/a?b=1&c=%20.") == Spans{
			{ "go to " },
			{ "https://example.com/a?b=1&c=%20", Mark::none, "https://example.com/a?b=1&c=%20" },
			{ "." } });
	};

	TEST_CASE("a bare URL in parentheses leaves the closing one out, and keeps one that pairs")
	{
		CHECK(Only("(http://a.com)") == Spans{ { "(" }, { "http://a.com", Mark::none, "http://a.com" }, { ")" } });
		CHECK(Only("(see https://a.com/A_(b))") == Spans{
			{ "(see " },
			{ "https://a.com/A_(b)", Mark::none, "https://a.com/A_(b)" },
			{ ")" } });
	};

	TEST_CASE("a bare URL runs to a space, '<' or an entity, less trailing punctuation")
	{
		CHECK(Only("https://a.com/x;y'z!?:*~_") == Spans{
			{ "https://a.com/x;y'z", Mark::none, "https://a.com/x;y'z" },
			{ "!?:*~_" } });
		CHECK(Only("https://a.com/x<b") == Spans{ { "https://a.com/x", Mark::none, "https://a.com/x" }, { "<b" } });
		CHECK(Only("https://a.com/x&amp;") == Spans{ { "https://a.com/x", Mark::none, "https://a.com/x" }, { "&" } });
		CHECK(Only("https://a.com/x&y") == Spans{ { "https://a.com/x&y", Mark::none, "https://a.com/x&y" } });
		CHECK(Only("www.a.com/b.") == Spans{ { "www.a.com/b", Mark::none, "http://www.a.com/b" }, { "." } });
	};

	TEST_CASE("a bare URL stops at a code span after it")
	{
		CHECK(Only("https://a.com/b`x`") == Spans{ { "https://a.com/b", Mark::none, "https://a.com/b" }, { "x", Mark::code } });
	};

	TEST_CASE("www and e-mail addresses link too")
	{
		CHECK(Only("www.a.com") == Spans{ { "www.a.com", Mark::none, "http://www.a.com" } });
		CHECK(Only("mail a@b.com") == Spans{ { "mail " }, { "a@b.com", Mark::none, "mailto:a@b.com" } });
	};

	TEST_CASE("a bare URL in bold or a bullet links")
	{
		CHECK(Only("**https://a.com/x**") == Spans{ { "https://a.com/x", Mark::strong, "https://a.com/x" } });
		CHECK(Only("- https://a.com") == Spans{ { "https://a.com", Mark::none, "https://a.com" } });
	};

	TEST_CASE("a scheme inside a word is not a URL")
	{
		CHECK_FALSE(HasLink("xhttps://a.com"));
	};

	TEST_CASE("brackets that are no link stay as written")
	{
		for (const std::string_view text : { "[a] (b)", "[a](b", "[a]" })
		{
			CAPTURE(text);
			CHECK(Only(text) == Spans{ { std::string(text) } });
		};

		CHECK(Only("\\[a](b)") == Spans{ { "[a](b)" } });
	};

	TEST_CASE("an image that is no figure shows its caption, linking to the image")
	{
		CHECK(Only("![cap](https://a.com/x.png)") == Spans{ { "cap", Mark::none, "https://a.com/x.png" } });
	};

	TEST_CASE("only http and https are web URLs")
	{
		CHECK(IsWebUrl("http://a.com"));
		CHECK(IsWebUrl("https://a.com/x?id=1"));
		CHECK(IsWebUrl("HTTPS://A.COM"));

		for (const std::string_view url : { "", "https://", "http:/a.com", "file:///C:/Windows/notepad.exe", "javascript:alert(1)",
			"mailto:a@b.com", "ms-settings:display", "ftp://a.com", "https://a.com/x y", "https://a.com/\x01", " https://a.com", "C:/a.png" })
		{
			CAPTURE(url);
			CHECK_FALSE(IsWebUrl(url));
		};
	};

	#pragma endregion

	#pragma region Lists

	TEST_CASE("a tight list's items carry their bullet and no gap between them")
	{
		const std::string text = "- a\n- b";
		const Document document = Parse(text);

		REQUIRE(document.blocks.size() == 2);

		for (const Block& block : document.blocks)
			CHECK(block.containers == std::vector<Container>{ { ContainerKind::Bullet, 0, false, true } });

		CHECK_FALSE(document.blocks[1].spaced);
		CHECK(WordsOf(document, text, document.blocks[1].runs) == "b");
	};

	TEST_CASE("star and plus are bullets too")
	{
		for (const std::string_view text : { "* a", "+ a" })
		{
			const Document document = Parse(text);

			REQUIRE(document.blocks.size() == 1);
			REQUIRE(document.blocks[0].containers.size() == 1);
			CHECK(document.blocks[0].containers[0].kind == ContainerKind::Bullet);
		};
	};

	TEST_CASE("an ordered list counts on from its first number")
	{
		const Document from_three = Parse("3. a\n4. b");
		const Document all_ones = Parse("1. a\n1. b\n1. c");
		const Document ten = Parse("10) a");

		REQUIRE(from_three.blocks.size() == 2);
		CHECK(from_three.blocks[0].containers.at(0).kind == ContainerKind::Ordered);
		CHECK(from_three.blocks[0].containers.at(0).number == 3);
		CHECK(from_three.blocks[1].containers.at(0).number == 4);

		REQUIRE(all_ones.blocks.size() == 3);
		CHECK(all_ones.blocks[2].containers.at(0).number == 3);

		REQUIRE(ten.blocks.size() == 1);
		CHECK(ten.blocks[0].containers.at(0).number == 10);
	};

	TEST_CASE("every item of an ordered list knows its largest number, nested lists their own")
	{
		const Document document = Parse("9. a\n   1. x\n   2. y\n10. b\n\n- c");

		REQUIRE(document.blocks.size() == 5);
		CHECK(document.blocks[0].containers.at(0).widest == 10);
		CHECK(document.blocks[1].containers.at(0).widest == 10);
		CHECK(document.blocks[1].containers.at(1).widest == 2);
		CHECK(document.blocks[2].containers.at(1).widest == 2);
		CHECK(document.blocks[3].containers.at(0).widest == 10);
		CHECK(document.blocks[4].containers.at(0).widest == 0);
	};

	TEST_CASE("a nested item's outer bullet is only marked on the outer item's first block")
	{
		const std::string text = "- a\n  - b\n    1. c\n- d";
		const Document document = Parse(text);

		REQUIRE(document.blocks.size() == 4);
		CHECK(document.blocks[0].containers == std::vector<Container>{ { ContainerKind::Bullet, 0, false, true } });
		CHECK(document.blocks[1].containers == std::vector<Container>{
			{ ContainerKind::Bullet, 0, false, false },
			{ ContainerKind::Bullet, 0, false, true } });
		CHECK(document.blocks[2].containers == std::vector<Container>{
			{ ContainerKind::Bullet, 0, false, false },
			{ ContainerKind::Bullet, 0, false, false },
			{ ContainerKind::Ordered, 1, false, true, 1 } });
		CHECK(document.blocks[3].containers == std::vector<Container>{ { ContainerKind::Bullet, 0, false, true } });

		for (const Block& block : document.blocks)
			CHECK_FALSE(block.spaced);

		CHECK(WordsOf(document, text, document.blocks[2].runs) == "c");
	};

	TEST_CASE("a loose list spaces its items")
	{
		const Document document = Parse("- a\n\n- b");

		REQUIRE(document.blocks.size() == 2);
		CHECK(document.blocks[1].spaced);
		CHECK(document.blocks[1].containers.at(0).marker);
	};

	TEST_CASE("an item's later paragraphs stay in it without its marker")
	{
		const std::string text = "- a\n\n  more\n- b";
		const Document document = Parse(text);

		REQUIRE(document.blocks.size() == 3);
		CHECK(document.blocks[1].containers == std::vector<Container>{ { ContainerKind::Bullet, 0, false, false } });
		CHECK(document.blocks[1].spaced);
		CHECK(WordsOf(document, text, document.blocks[1].runs) == "more");
	};

	TEST_CASE("a fence inside an item is code in that item")
	{
		const std::string text = "- a\n  ```\n  x\n  ```";
		const Document document = Parse(text);

		REQUIRE(document.blocks.size() == 2);
		CHECK(document.blocks[1].kind == BlockKind::Code);
		CHECK(document.blocks[1].containers == std::vector<Container>{ { ContainerKind::Bullet, 0, false, false } });
		CHECK(CodeLines(document, text, document.blocks[1]) == std::vector<std::string>{ "x" });
	};

	TEST_CASE("a list after a paragraph, and a paragraph after a list, get a gap")
	{
		const std::string text = "a\n\n- b\n\nc";
		const Document document = Parse(text);

		REQUIRE(document.blocks.size() == 3);
		CHECK(document.blocks[1].spaced);
		CHECK(document.blocks[2].spaced);
		CHECK(document.blocks[2].containers.empty());
	};

	TEST_CASE("task items are ticked or not and lose their boxes from the text")
	{
		const std::string text = "- [ ] a\n- [x] b\n- [X] c\n1. [x] d";
		const Document document = Parse(text);

		REQUIRE(document.blocks.size() == 4);
		CHECK(document.blocks[0].containers == std::vector<Container>{ { ContainerKind::Task, 0, false, true } });
		CHECK(document.blocks[1].containers == std::vector<Container>{ { ContainerKind::Task, 0, true, true } });
		CHECK(document.blocks[2].containers.at(0).checked);
		REQUIRE(document.blocks[3].containers.size() == 1);
		CHECK(document.blocks[3].containers[0].kind == ContainerKind::Task);
		CHECK(document.blocks[3].containers[0].checked);
		CHECK(WordsOf(document, text, document.blocks[0].runs) == "a");
		CHECK(WordsOf(document, text, document.blocks[1].runs) == "b");
	};

	TEST_CASE("brackets that are not a box stay in the item's text")
	{
		const std::string text = "- [y] a";
		const Document document = Parse(text);

		REQUIRE(document.blocks.size() == 1);
		CHECK(document.blocks[0].containers.at(0).kind == ContainerKind::Bullet);
		CHECK(WordsOf(document, text, document.blocks[0].runs) == "[y] a");
	};

	#pragma endregion

	#pragma region Quotes

	TEST_CASE("a quote loses its markers and its lines stay one paragraph")
	{
		const std::string text = "> a\n> b";
		const Document document = Parse(text);

		REQUIRE(document.blocks.size() == 1);
		REQUIRE(document.blocks[0].containers.size() == 1);
		CHECK(document.blocks[0].containers[0].kind == ContainerKind::Quote);
		CHECK(SpansOf(document, text, document.blocks[0].runs) == Spans{ { "a" }, { "\n", Mark::lineBreak }, { "b" } });
	};

	TEST_CASE("quotes nest and hold other blocks")
	{
		const std::string text = "> # T\n>\n> - a\n>\n> > b";
		const Document document = Parse(text);

		REQUIRE(document.blocks.size() == 3);
		CHECK(document.blocks[0].kind == BlockKind::Heading);
		CHECK(document.blocks[0].containers.size() == 1);
		REQUIRE(document.blocks[1].containers.size() == 2);
		CHECK(document.blocks[1].containers[0].kind == ContainerKind::Quote);
		CHECK(document.blocks[1].containers[1].kind == ContainerKind::Bullet);
		REQUIRE(document.blocks[2].containers.size() == 2);
		CHECK(document.blocks[2].containers[1].kind == ContainerKind::Quote);
		CHECK(WordsOf(document, text, document.blocks[2].runs) == "b");
	};

	TEST_CASE("a note quote shows its kind in place of its tag")
	{
		const std::string text = "> [!WARNING]\n> hot";
		const Document document = Parse(text);

		REQUIRE(document.blocks.size() >= 2);
		CHECK(SpansOf(document, text, document.blocks[0].runs) == Spans{ { "Warning", Mark::strong } });
		CHECK(WordsOf(document, text, document.blocks.back().runs) == "hot");

		for (const Block& block : document.blocks)
			CHECK(block.containers.at(0).kind == ContainerKind::Quote);
	};

	#pragma endregion

	#pragma region Tables

	TEST_CASE("a table keeps its alignments, head and cells, short rows filled out")
	{
		const std::string text = "| a | b | c | d |\n|:--|:-:|--:|---|\n| 1 | **2** | 3 | 4 |\n| 5 |";
		const Document document = Parse(text);

		REQUIRE(document.blocks.size() == 1);

		const Block& table = document.blocks[0];

		CHECK(table.kind == BlockKind::Table);
		CHECK(table.columns == std::vector<Align>{ Align::Left, Align::Centre, Align::Right, Align::Default });
		CHECK(table.headRows == 1);
		REQUIRE(table.rows.size() == 3);

		for (const std::vector<Cell>& row : table.rows)
			CHECK(row.size() == 4);

		CHECK(WordsOf(document, text, table.rows[0][0].runs) == "a");
		CHECK(SpansOf(document, text, table.rows[1][1].runs) == Spans{ { "2", Mark::strong } });
		CHECK(WordsOf(document, text, table.rows[2][0].runs) == "5");
		CHECK(table.rows[2][1].runs.empty());
	};

	TEST_CASE("an escaped pipe is part of its cell")
	{
		const std::string text = "| a \\| b |\n|---|";
		const Document document = Parse(text);

		REQUIRE(document.blocks.size() == 1);
		REQUIRE(document.blocks[0].rows.size() == 1);
		CHECK(WordsOf(document, text, document.blocks[0].rows[0][0].runs) == "a | b");
	};

	TEST_CASE("a header with no line under it yet is a paragraph")
	{
		const std::string text = "| a | b |\n| -";
		const Document document = Parse(text);

		REQUIRE(document.blocks.size() == 1);
		CHECK(document.blocks[0].kind == BlockKind::Paragraph);
	};

	TEST_CASE("a header with more cells than the line under it is a paragraph that keeps them all")
	{
		const std::string text = "| a | b |\n| --- |";
		const Document document = Parse(text);

		REQUIRE(document.blocks.size() == 1);
		CHECK(document.blocks[0].kind == BlockKind::Paragraph);
		CHECK(WordsOf(document, text, document.blocks[0].runs) == "| a | b |\n| --- |");
	};

	#pragma endregion

	#pragma region Figures

	TEST_CASE("a figure stands in its own block between the words around it")
	{
		const std::string text = "before ![a](C:/b.png) after";
		const Document document = Parse(text);

		REQUIRE(document.blocks.size() == 3);
		CHECK(Trimmed(WordsOf(document, text, document.blocks[0].runs)) == "before");
		CHECK(document.blocks[1].kind == BlockKind::Figure);
		CHECK(StringOf(document, document.blocks[1].path) == "C:/b.png");
		REQUIRE(document.blocks[1].runs.size() == 1);
		CHECK(text.substr(document.blocks[1].runs[0].begin, document.blocks[1].runs[0].end - document.blocks[1].runs[0].begin) == "![a](C:/b.png)");
		CHECK(Trimmed(WordsOf(document, text, document.blocks[2].runs)) == "after");
	};

	TEST_CASE("the blocks a figure splits a paragraph into keep together, with no gap between them")
	{
		const std::string text = "one\n\nbefore\n![a](C:/b.png)\n![c](C:/d.png)\nafter\n\nnext";
		const Document document = Parse(text);

		REQUIRE(document.blocks.size() == 6);

		for (size_t index = 2; index < 5; index++)
		{
			CAPTURE(index);
			CHECK_FALSE(document.blocks[index].spaced);
		};

		CHECK(document.blocks[1].spaced);
		CHECK(document.blocks[5].spaced);
	};

	TEST_CASE("a figure that starts a paragraph is spaced from the one before")
	{
		const Document document = Parse("one\n\n![a](C:/b.png)\ntwo");

		REQUIRE(document.blocks.size() == 3);
		CHECK(document.blocks[1].spaced);
		CHECK_FALSE(document.blocks[2].spaced);
	};

	TEST_CASE("a figure alone is one block")
	{
		const Document document = Parse("![**a**](C:/b.png)");

		REQUIRE(document.blocks.size() == 1);
		CHECK(document.blocks[0].kind == BlockKind::Figure);
	};

	TEST_CASE("the ways of writing a path all find it")
	{
		CHECK(FigurePaths("![a](C:\\b\\c.png)") == Paths{ "C:\\b\\c.png" });
		CHECK(FigurePaths("![a](C:\\Users\\x\\My Pics\\c.png)") == Paths{ "C:\\Users\\x\\My Pics\\c.png" });
		CHECK(FigurePaths("![a](C:\\Users\\x\\.claude\\c.png)") == Paths{ "C:\\Users\\x\\.claude\\c.png" });
		CHECK(FigurePaths("![a](<C:/my shots/c.png>)") == Paths{ "C:/my shots/c.png" });
		CHECK(FigurePaths("![a](C:/my shots/c.png)") == Paths{ "C:/my shots/c.png" });
		CHECK(FigurePaths("![a](C:/b (1).png)") == Paths{ "C:/b (1).png" });
		CHECK(FigurePaths("![](file:///C:/b.png)") == Paths{ "C:/b.png" });
		CHECK(FigurePaths("![a](file:///C:/my%20shots/c.png)") == Paths{ "C:/my shots/c.png" });
		CHECK(FigurePaths("![a](C:/a.png) ![b](D:/b.jpg)") == Paths{ "C:/a.png", "D:/b.jpg" });
	};

	TEST_CASE("what cannot be shown is no figure")
	{
		for (const std::string_view text : { "![a](https://example.com/b.png)", "![a](relative/b.png)", "![a](C:/b.txt)",
			"`![a](C:/b.png)`", "```\n![a](C:/b.png)\n```", "![a](C:/b.png", "![a](//server/share/b.png)", "![a](//?/C:/b.png)",
			"![a](//./C:/b.png)", "![a](/b.png)", "![a](C:/b.png:hidden.png)" })
		{
			CAPTURE(text);
			CHECK(FigurePaths(text).empty());
			CHECK(Count(Parse(text), BlockKind::Figure) == 0);
		};
	};

	TEST_CASE("a figure's path in code shows as it was written")
	{
		const std::string span = "`![a](C:\\My Pics\\b.png)`";
		const std::string fence = "```\n![a](C:\\My Pics\\b.png)\n```";
		const Document fenced = Parse(fence);

		CHECK(Only(span) == Spans{ { "![a](C:\\My Pics\\b.png)", Mark::code } });
		REQUIRE(fenced.blocks.size() == 1);
		CHECK(CodeLines(fenced, fence, fenced.blocks[0]) == std::vector<std::string>{ "![a](C:\\My Pics\\b.png)" });
	};

	TEST_CASE("a figure still being written shows as the text so far")
	{
		for (const std::string_view text : { "![a](C:\\My Pics\\b.pn", "![a](C:/b.png", "![a" })
		{
			CAPTURE(text);
			CHECK(Only(text) == Spans{ { std::string(text) } });
		};
	};

	TEST_CASE("a figure in a list item stays in the item")
	{
		const Document document = Parse("- ![a](C:/b.png)\n- c");

		REQUIRE(document.blocks.size() == 2);
		CHECK(document.blocks[0].kind == BlockKind::Figure);
		CHECK(document.blocks[0].containers == std::vector<Container>{ { ContainerKind::Bullet, 0, false, true } });
	};

	TEST_CASE("a file link decodes its escapes, and a path or a broken escape stays as it is")
	{
		CHECK(FigureFile("C:/b.png") == "C:/b.png");
		CHECK(FigureFile("file:///C:/a%41b.png") == "C:/aAb.png");
		CHECK(FigureFile("file:///C:/a%zzb.png") == "C:/a%zzb.png");
		CHECK(FigureFile("file:///C:/b%4") == "C:/b%4");
	};

	#pragma endregion

	#pragma region Footnotes

	TEST_CASE("a footnote shows its number where it is cited and its text at the end")
	{
		const std::string text = "a[^n]\n\n[^n]: b";
		const Document document = Parse(text);

		REQUIRE(document.blocks.size() == 2);
		CHECK(WordsOf(document, text, document.blocks[0].runs) == "a[1]");
		CHECK(WordsOf(document, text, document.blocks[1].runs) == "b");
		CHECK(document.blocks[1].containers == std::vector<Container>{ { ContainerKind::Ordered, 1, false, true, 1 } });
		CHECK(document.blocks[1].spaced);
	};

	#pragma endregion

	#pragma region Streaming

	TEST_CASE("markup still open shows as the text so far")
	{
		for (const std::string_view text : { "a **b", "a *b", "~~b", "`b", "[a](https://a", "[a", "<https://a.com" })
		{
			CAPTURE(text);
			CHECK(WordsOf(Parse(text), text, Parse(text).blocks.at(0).runs) == text);
			CHECK_FALSE(std::ranges::any_of(Parse(text).blocks.at(0).runs, [](const Run& run) { return run.marks != Mark::none; }));
		};
	};

	TEST_CASE("blocks before the one being written parse the same as more arrives")
	{
		const std::string before = "# T\n\n- a\n- b\n\nwords";
		const std::string after = before + " and more\n\n```\nx";
		const Document old = Parse(before);
		const Document grown = Parse(after);

		REQUIRE(old.blocks.size() == 4);
		REQUIRE(grown.blocks.size() == 5);

		for (size_t at = 0; at < 3; ++at)
		{
			CAPTURE(at);
			CHECK(old.blocks[at] == grown.blocks[at]);
		};
	};

	TEST_CASE("every prefix of a reply parses to runs inside it")
	{
		const std::string text =
			"# Title &amp; more\n\nSome **bold**, *it*, ~~gone~~ and `code` with [a link](https://a.com/x?y=1) and https://b.com.\n"
			"Next line\\\nbroken.\n\n- one\n  - two [^1]\n1. three\n- [x] done\n\n> quoted\n> > deeper\n\n> [!TIP]\n> tip\n\n"
			"| a | b |\n|:-|-:|\n| 1 | 2 |\n\n---\n\n![shot](C:\\My Pics\\a.png)\n\n```cpp\nint a;\n```\n\n[^1]: note \xC3\xA9";

		for (size_t length = 0; length <= text.size(); ++length)
		{
			const std::string_view prefix = std::string_view(text).substr(0, length);
			const Document document = Parse(prefix);

			CAPTURE(prefix);

			const auto check = [&document, &prefix](const std::vector<Run>& runs)
			{
				for (const Run& run : runs)
				{
					CHECK(run.begin <= run.end);
					CHECK(run.end <= prefix.size());
					CHECK(run.link <= document.strings.size());
					CHECK(run.shown <= document.strings.size());
				};
			};

			for (const Block& block : document.blocks)
			{
				check(block.runs);
				CHECK(block.path <= document.strings.size());

				for (const std::vector<Cell>& row : block.rows)
				{
					CHECK(row.size() == block.columns.size());

					for (const Cell& cell : row)
						check(cell.runs);
				};
			};
		};
	};

	TEST_CASE("parsing the same text twice gives the same document")
	{
		const std::string text = "a [b](https://b.com) &amp;\n\n| x |\n|---|\n| y |";

		CHECK(Parse(text) == Parse(text));
	};

	#pragma endregion

	#pragma region Lines

	TEST_CASE("a diff colours its lines and plain text does not")
	{
		const std::string text = "-a\n+b\nc";
		const Document diff = Lines(text, true);
		const Document plain = Lines(text, false);

		REQUIRE(diff.blocks.size() == 3);
		CHECK(SpansOf(diff, text, diff.blocks[0].runs) == Spans{ { "-a", Mark::removed } });
		CHECK(SpansOf(diff, text, diff.blocks[1].runs) == Spans{ { "+b", Mark::added } });
		CHECK(SpansOf(diff, text, diff.blocks[2].runs) == Spans{ { "c" } });
		REQUIRE(plain.blocks.size() == 3);
		CHECK(SpansOf(plain, text, plain.blocks[0].runs) == Spans{ { "-a" } });
	};

	TEST_CASE("lines are taken as written, markup and all")
	{
		const std::string text = "**a** [b](https://b.com)";
		const Document document = Lines(text, false);

		REQUIRE(document.blocks.size() == 1);
		CHECK(document.blocks[0].kind == BlockKind::Paragraph);
		CHECK(SpansOf(document, text, document.blocks[0].runs) == Spans{ { text } });
	};

	TEST_CASE("lines drop their carriage returns, and a final line end leaves an empty line")
	{
		const std::string text = "+a\r\n\r\n-b\r\n";
		const Document document = Lines(text, true);

		REQUIRE(document.blocks.size() == 4);
		CHECK(SpansOf(document, text, document.blocks[0].runs) == Spans{ { "+a", Mark::added } });
		CHECK(document.blocks[1].runs.empty());
		CHECK(SpansOf(document, text, document.blocks[2].runs) == Spans{ { "-b", Mark::removed } });
		CHECK(document.blocks[3].runs.empty());

		for (const Block& block : document.blocks)
		{
			CHECK_FALSE(block.spaced);
			CHECK(block.containers.empty());
		};
	};

	TEST_CASE("no string is empty")
	{
		CHECK(StringOf(Document{ }, 0).empty());
	};

	#pragma endregion
};
