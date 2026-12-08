#include "doctest.h"

#include "TextLayout.h"

#include <algorithm>
#include <string>
#include <string_view>
#include <vector>

using namespace Loom::TextLayout;

#pragma region Helpers

namespace
{
	constexpr float letter = 10;
	constexpr float line = 20;
	constexpr float indent = 15;
	constexpr float wide = 1000;
	constexpr float narrow = letter * 8;

	float Width(std::string_view text)
	{
		float width = 0;

		for (size_t at = 0; at < text.size(); at += CodePointLength(text[at]))
			width += letter;

		return width;
	};

	// A run as the reader sees it: its text, its style and where it links.
	struct Shown final
	{
		std::string text;
		Style style = Style::Plain;
		std::string link;

		bool operator==(const Shown&) const = default;
	};

	std::vector<Shown> Runs(
		std::string_view text,
		const Paragraph& paragraph)
	{
		std::vector<Shown> shown;

		for (const Run& run : paragraph.runs)
			shown.push_back({
				std::string(text.substr(run.begin, run.end - run.begin)),
				run.style,
				std::string(text.substr(run.linkBegin, run.linkEnd - run.linkBegin)) });

		return shown;
	};

	std::vector<Shown> Only(std::string_view text)
	{
		const std::vector<Paragraph> paragraphs = ParseMarkdown(text);

		REQUIRE(paragraphs.size() == 1);

		return Runs(text, paragraphs[0]);
	};

	bool HasLink(std::string_view text)
	{
		const std::vector<Paragraph> paragraphs = ParseMarkdown(text);

		return std::ranges::any_of(paragraphs, [](const Paragraph& paragraph)
		{
			return std::ranges::any_of(paragraph.runs, [](const Run& run) { return run.linkEnd > run.linkBegin; });
		});
	};

	std::string Slice(
		std::string_view text,
		const Piece& piece)
	{
		return std::string(text.substr(piece.begin, piece.end - piece.begin));
	};
};

#pragma endregion

TEST_SUITE("Markdown links")
{
	#pragma region Parse

	TEST_CASE("a link in a bullet shows its label, non-ASCII included, and links to its URL")
	{
		const std::string text = "- [Pok\xC3\xA9mon Showdown formats.ts](https://raw.githubusercontent.com/smogon/pokemon-showdown/master/config/formats.ts)";
		const std::vector<Paragraph> paragraphs = ParseMarkdown(text);

		REQUIRE(paragraphs.size() == 1);
		CHECK(paragraphs[0].bullet);
		CHECK(Runs(text, paragraphs[0]) == std::vector<Shown>{
			{ "Pok\xC3\xA9mon Showdown formats.ts", Style::Plain, "https://raw.githubusercontent.com/smogon/pokemon-showdown/master/config/formats.ts" } });
	};

	TEST_CASE("a URL keeps its query string")
	{
		const std::string text = "- [Smogon Doubles OU post mentioning past ban discussion](https://www.smogon.com/forums/goto/post?id=9728723)";

		CHECK(Only(text) == std::vector<Shown>{
			{ "Smogon Doubles OU post mentioning past ban discussion", Style::Plain, "https://www.smogon.com/forums/goto/post?id=9728723" } });
	};

	TEST_CASE("several links on one line each keep their own URL")
	{
		CHECK(Only("see [a](https://a.com) and [b](https://b.com/x#y).") == std::vector<Shown>{
			{ "see ", Style::Plain, "" },
			{ "a", Style::Plain, "https://a.com" },
			{ " and ", Style::Plain, "" },
			{ "b", Style::Plain, "https://b.com/x#y" },
			{ ".", Style::Plain, "" } });
	};

	TEST_CASE("a link inside bold is a bold link")
	{
		CHECK(Only("**[a](https://a.com)**") == std::vector<Shown>{ { "a", Style::Strong, "https://a.com" } });
	};

	TEST_CASE("bold inside a label keeps the link across both styles")
	{
		CHECK(Only("[**a** b](https://a.com)") == std::vector<Shown>{
			{ "a", Style::Strong, "https://a.com" },
			{ " b", Style::Plain, "https://a.com" } });
	};

	TEST_CASE("a link inside italics links and the italic text around it does not")
	{
		CHECK(Only("*see [a](https://a.com)*") == std::vector<Shown>{
			{ "see ", Style::Plain, "" },
			{ "a", Style::Plain, "https://a.com" } });
	};

	TEST_CASE("a link in a heading or a quote takes the line's style")
	{
		CHECK(Only("## [a](https://a.com)") == std::vector<Shown>{ { "a", Style::Strong, "https://a.com" } });
		CHECK(Only("> [a](https://a.com)") == std::vector<Shown>{ { "a", Style::Quote, "https://a.com" } });
	};

	TEST_CASE("a title after the destination is not part of the URL")
	{
		CHECK(Only("[a](https://a.com \"Title\")") == std::vector<Shown>{ { "a", Style::Plain, "https://a.com" } });
	};

	TEST_CASE("an angle-bracketed destination drops its brackets")
	{
		CHECK(Only("[a](<https://a.com/x y>)") == std::vector<Shown>{ { "a", Style::Plain, "https://a.com/x y" } });
	};

	TEST_CASE("parentheses that pair up stay in a destination")
	{
		CHECK(Only("[a](https://en.wikipedia.org/wiki/A_(b))") == std::vector<Shown>{
			{ "a", Style::Plain, "https://en.wikipedia.org/wiki/A_(b)" } });
	};

	TEST_CASE("links in code spans stay literal")
	{
		CHECK(Only("`[a](https://a.com)` `https://b.com`") == std::vector<Shown>{
			{ "[a](https://a.com)", Style::Code, "" },
			{ " ", Style::Plain, "" },
			{ "https://b.com", Style::Code, "" } });
	};

	TEST_CASE("links in a fence stay literal")
	{
		const std::string text = "```\n[a](https://a.com)\nhttps://b.com <https://c.com>\n```";
		const std::vector<Paragraph> paragraphs = ParseMarkdown(text);

		REQUIRE(paragraphs.size() == 2);
		CHECK(Runs(text, paragraphs[0]) == std::vector<Shown>{ { "[a](https://a.com)", Style::Fence, "" } });
		CHECK(Runs(text, paragraphs[1]) == std::vector<Shown>{ { "https://b.com <https://c.com>", Style::Fence, "" } });
	};

	TEST_CASE("a bare URL links to itself, without the punctuation that ends its sentence")
	{
		CHECK(Only("go to https://example.com/a?b=1&c=%20.") == std::vector<Shown>{
			{ "go to ", Style::Plain, "" },
			{ "https://example.com/a?b=1&c=%20", Style::Plain, "https://example.com/a?b=1&c=%20" },
			{ ".", Style::Plain, "" } });
	};

	TEST_CASE("a bare URL in parentheses leaves the closing one out, and keeps one that pairs")
	{
		CHECK(Only("(http://a.com)") == std::vector<Shown>{
			{ "(", Style::Plain, "" },
			{ "http://a.com", Style::Plain, "http://a.com" },
			{ ")", Style::Plain, "" } });

		CHECK(Only("(see https://a.com/A_(b))") == std::vector<Shown>{
			{ "(see ", Style::Plain, "" },
			{ "https://a.com/A_(b)", Style::Plain, "https://a.com/A_(b)" },
			{ ")", Style::Plain, "" } });
	};

	TEST_CASE("a bare URL in bold or a bullet links")
	{
		CHECK(Only("**HTTPS://A.com/x**") == std::vector<Shown>{ { "HTTPS://A.com/x", Style::Strong, "HTTPS://A.com/x" } });
		CHECK(Only("- https://a.com") == std::vector<Shown>{ { "https://a.com", Style::Plain, "https://a.com" } });
	};

	TEST_CASE("a scheme inside a word or with nothing after it is not a URL")
	{
		CHECK_FALSE(HasLink("xhttps://a.com"));
		CHECK_FALSE(HasLink("https:// a"));
	};

	TEST_CASE("an autolink shows its URL without the angle brackets")
	{
		CHECK(Only("at <https://a.com/x?y=1> now") == std::vector<Shown>{
			{ "at ", Style::Plain, "" },
			{ "https://a.com/x?y=1", Style::Plain, "https://a.com/x?y=1" },
			{ " now", Style::Plain, "" } });
	};

	TEST_CASE("image syntax that is no figure stays as written")
	{
		const std::string text = "![cap](https://a.com/x.png)";

		CHECK(Only(text) == std::vector<Shown>{ { text, Style::Plain, "" } });
	};

	TEST_CASE("a figure is still a figure")
	{
		const std::vector<Paragraph> paragraphs = ParseMarkdown("![a](C:/b.png)");

		REQUIRE(paragraphs.size() == 1);
		CHECK(IsFigure(paragraphs[0]));
	};

	TEST_CASE("brackets that are no link stay as written")
	{
		for (const std::string_view text : { "[a] (b)", "[](b)", "[a]()", "[a](b", "\\[a](b)", "[a]" })
		{
			CAPTURE(text);
			CHECK(Only(text) == std::vector<Shown>{ { std::string(text), Style::Plain, "" } });
		};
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

	TEST_CASE("an autolink of another scheme still shows as a link, for the view to refuse")
	{
		CHECK(Only("<javascript:alert(1)>") == std::vector<Shown>{ { "javascript:alert(1)", Style::Plain, "javascript:alert(1)" } });
	};

	#pragma endregion

	#pragma region Layout

	TEST_CASE("a label wrapped across lines links on every line")
	{
		const std::string text = "see [one two three four](https://a.com) end";
		const Layout layout = LayOut(text, ParseMarkdown(text), narrow, line, indent, Width);

		std::vector<float> linkedLines;

		for (const Piece& piece : layout.pieces)
			if (piece.linkEnd > piece.linkBegin)
			{
				CHECK(LinkOf(text, piece) == "https://a.com");

				if (std::ranges::find(linkedLines, piece.y) == linkedLines.end())
					linkedLines.push_back(piece.y);
			};

		CHECK(linkedLines.size() >= 2);

		const Piece* const second = LinkAt(layout, text, letter / 2, linkedLines[1] + line / 2, line, Width);

		REQUIRE(second != nullptr);
		CHECK(LinkOf(text, *second) == "https://a.com");
	};

	TEST_CASE("a bare URL longer than a line breaks and links on every piece")
	{
		const std::string text = "https://example.com/a/very/long/path";
		const Layout layout = LayOut(text, ParseMarkdown(text), narrow, line, indent, Width);

		REQUIRE(layout.pieces.size() > 2);

		for (const Piece& piece : layout.pieces)
			CHECK(LinkOf(text, piece) == text);
	};

	TEST_CASE("a link and the text beside it are separate pieces")
	{
		const std::string text = "x [a](https://a.com)[b](https://b.com) y";
		const Layout layout = LayOut(text, ParseMarkdown(text), wide, line, indent, Width);

		REQUIRE(layout.pieces.size() == 4);
		CHECK(Slice(text, layout.pieces[0]) == "x ");
		CHECK(LinkOf(text, layout.pieces[0]).empty());
		CHECK(Slice(text, layout.pieces[1]) == "a");
		CHECK(LinkOf(text, layout.pieces[1]) == "https://a.com");
		CHECK(Slice(text, layout.pieces[2]) == "b");
		CHECK(LinkOf(text, layout.pieces[2]) == "https://b.com");
	};

	TEST_CASE("a point on plain text or off the text is on no link")
	{
		const std::string text = "x [a](https://a.com)";
		const Layout layout = LayOut(text, ParseMarkdown(text), wide, line, indent, Width);

		CHECK(LinkAt(layout, text, letter / 2, line / 2, line, Width) == nullptr);
		CHECK(LinkAt(layout, text, letter * 2.5f, line / 2, line, Width) != nullptr);
		CHECK(LinkAt(layout, text, letter * 4, line / 2, line, Width) == nullptr);
		CHECK(LinkAt(layout, text, letter * 2.5f, line * 1.5f, line, Width) == nullptr);
	};

	#pragma endregion
};
