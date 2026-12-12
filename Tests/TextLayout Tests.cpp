#include "doctest.h"

#include "TextLayout.h"

#include <algorithm>
#include <string>
#include <string_view>
#include <vector>

using namespace Loom::TextLayout;
using namespace Loom::Markdown;

#pragma region Helpers

namespace
{
	constexpr float letter = 10;
	constexpr float line = 20;
	constexpr float indent = 15;
	constexpr float wide = 1000;
	constexpr float narrow = letter * 8;
	constexpr float gap = line / 2;
	constexpr size_t row_bytes = 5;

	// Every code point the same width, so positions read as character counts.
	float Width(std::string_view text)
	{
		float width = 0;

		for (size_t at = 0; at < text.size(); at += CodePointLength(text[at]))
			width += letter;

		return width;
	};

	Wrap Rows(size_t bytes)
	{
		return [bytes](std::string_view text) { return std::min(bytes, text.size()); };
	};

	// Text parsed and laid out, kept together since each refers to the one before.
	struct Laid final
	{
		std::string text;
		Document document;
		Layout layout;
	};

	Laid Lay(
		std::string_view text,
		float width,
		const FigureHeight& figureHeight = { })
	{
		Laid laid{ std::string(text), Parse(text) };

		laid.layout = LayOut(laid.text, laid.document, width, line, indent, Width, figureHeight);

		return laid;
	};

	std::string Slice(
		const Laid& laid,
		const Piece& piece)
	{
		return std::string(Shown(laid.document, laid.text, { piece.begin, piece.end, piece.marks, piece.link, piece.shown }));
	};

	std::vector<std::string> Slices(const Laid& laid)
	{
		std::vector<std::string> slices;

		for (const Piece& piece : laid.layout.pieces)
			slices.push_back(Slice(laid, piece));

		return slices;
	};

	const Piece& PieceOf(
		const Laid& laid,
		std::string_view shown)
	{
		const auto found = std::ranges::find_if(laid.layout.pieces, [&laid, shown](const Piece& piece) { return Slice(laid, piece) == shown; });

		REQUIRE(found != laid.layout.pieces.end());

		return *found;
	};

	std::vector<Ornament> OrnamentsOf(
		const Laid& laid,
		OrnamentKind kind)
	{
		std::vector<Ornament> found;

		std::ranges::copy_if(laid.layout.ornaments, std::back_inserter(found), [kind](const Ornament& ornament) { return ornament.kind == kind; });

		return found;
	};

	std::string LinkOf(
		const Laid& laid,
		const Piece& piece)
	{
		return std::string(StringOf(laid.document, piece.link));
	};

	size_t OffsetIn(
		const Laid& laid,
		float x,
		float y)
	{
		return OffsetAt(laid.layout, laid.document, laid.text, x, y, line, Width);
	};

	bool OnTextIn(
		const Laid& laid,
		float x,
		float y)
	{
		return OnText(laid.layout, laid.document, laid.text, x, y, line, Width);
	};

	const Piece* LinkIn(
		const Laid& laid,
		float x,
		float y)
	{
		return LinkAt(laid.layout, laid.document, laid.text, x, y, line, Width);
	};
};

#pragma endregion

TEST_SUITE("LayOut")
{
	#pragma region Text

	TEST_CASE("words of one look on one line make one piece")
	{
		CHECK(Slices(Lay("one two three", wide)) == std::vector<std::string>{ "one two three" });
	};

	TEST_CASE("words wrap at the width")
	{
		const Laid laid = Lay("aaa bbb ccc", narrow);

		CHECK(Slices(laid) == std::vector<std::string>{ "aaa bbb ", "ccc" });
		CHECK(laid.layout.pieces[1].x == 0);
		CHECK(laid.layout.pieces[1].y == line);
		CHECK(laid.layout.height == line * 2);
	};

	TEST_CASE("a word wider than the line breaks, keeping code points whole")
	{
		CHECK(Slices(Lay("abcdefghij", letter * 4)) == std::vector<std::string>{ "abcd", "efgh", "ij" });
		CHECK(Slices(Lay("\xC3\xA9\xC3\xA9\xC3\xA9", letter * 2)) == std::vector<std::string>{ "\xC3\xA9\xC3\xA9", "\xC3\xA9" });
	};

	TEST_CASE("a width narrower than one letter still ends")
	{
		CHECK(Lay("ab", 1).layout.pieces.size() == 2);
	};

	TEST_CASE("empty text lays out as nothing")
	{
		const Laid laid = Lay("", letter);

		CHECK(laid.layout.pieces.empty());
		CHECK(laid.layout.ornaments.empty());
		CHECK(laid.layout.height == 0);
	};

	TEST_CASE("marked runs on a line advance past each other, measured without their markers")
	{
		const Laid laid = Lay("ab **cd** ef", wide);

		CHECK(Slices(laid) == std::vector<std::string>{ "ab ", "cd", " ef" });
		CHECK(laid.layout.pieces[1].x == letter * 3);
		CHECK(laid.layout.pieces[1].marks == Mark::strong);
		CHECK(laid.layout.pieces[2].x == letter * 5);
	};

	TEST_CASE("text shown in place of its source is measured as shown")
	{
		const Laid laid = Lay("a &amp; b", wide);

		CHECK(PieceOf(laid, "&").shown != 0);
		CHECK(PieceOf(laid, " b").x == letter * 3);
	};

	TEST_CASE("a line break starts a new line")
	{
		const Laid laid = Lay("a\nb", wide);

		CHECK(Slices(laid) == std::vector<std::string>{ "a", "b" });
		CHECK(laid.layout.pieces[1].x == 0);
		CHECK(laid.layout.pieces[1].y == line);
	};

	TEST_CASE("each block records where it starts, before its gap, and a gap is half a line")
	{
		const Laid laid = Lay("one\n\ntwo", wide);

		REQUIRE(laid.layout.starts.size() == 2);
		CHECK(laid.layout.starts[0].piece == 0);
		CHECK(laid.layout.starts[0].y == 0);
		CHECK(laid.layout.starts[1].piece == 1);
		CHECK(laid.layout.starts[1].y == line);
		REQUIRE(laid.layout.pieces.size() == 2);
		CHECK(laid.layout.pieces[1].y == line + gap);
		CHECK(laid.layout.height == line * 2 + gap);
	};

	#pragma endregion

	#pragma region Blocks

	TEST_CASE("a level one or two heading has a rule under it and a level three does not")
	{
		const Laid ruled = Lay("# T\n\nb", wide);
		const Laid plain = Lay("### T\n\nb", wide);
		const std::vector<Ornament> rules = OrnamentsOf(ruled, OrnamentKind::Rule);

		REQUIRE(rules.size() == 1);
		CHECK(rules[0].y >= line);
		CHECK(rules[0].y + rules[0].height <= PieceOf(ruled, "b").y);
		CHECK(rules[0].width == wide);
		CHECK(OrnamentsOf(plain, OrnamentKind::Rule).empty());
		CHECK(PieceOf(ruled, "T").marks == Mark::heading);
	};

	TEST_CASE("a rule takes a line across the width")
	{
		const Laid laid = Lay("a\n\n---\n\nb", wide);
		const std::vector<Ornament> rules = OrnamentsOf(laid, OrnamentKind::Rule);

		REQUIRE(rules.size() == 1);
		CHECK(rules[0].x == 0);
		CHECK(rules[0].width == wide);
		CHECK(rules[0].height == line);
		CHECK(PieceOf(laid, "b").y >= rules[0].y + line);
	};

	TEST_CASE("code sits in a frame under a header with a copy button, keeps its spaces and takes a line for an empty one")
	{
		const Laid laid = Lay("```\n  a\n\nb\n```", wide);

		REQUIRE(laid.layout.frames.size() == 1);

		const CodeFrame& frame = laid.layout.frames[0];

		CHECK(Slices(laid) == std::vector<std::string>{ "  a", "b" });
		CHECK(frame.block == 0);
		CHECK(frame.header == Box{ 0, 0, wide, line });
		CHECK(frame.copy == Box{ wide - line, 0, line, line });
		CHECK(frame.body.x > 0);
		CHECK(frame.body.y == line);
		CHECK(frame.body.x * 2 + frame.body.width == wide);
		CHECK(frame.body.height == line * 3);
		CHECK(frame.bar == Box{ });
		CHECK(frame.outer.y == 0);
		CHECK(frame.outer.width == wide);
		CHECK(frame.outer.y + frame.outer.height > frame.body.y + frame.body.height);
		CHECK(laid.layout.height >= frame.outer.y + frame.outer.height);

		for (const Piece& piece : laid.layout.pieces)
		{
			CHECK(piece.frame == 1);
			CHECK(piece.marks == Mark::fence);
			CHECK(piece.x == frame.body.x);
		};

		CHECK(laid.layout.pieces[0].y == line);
		CHECK(laid.layout.pieces[1].y == line * 3);
	};

	TEST_CASE("a code line wider than its frame does not wrap, and the frame gets a bar under it")
	{
		const Laid laid = Lay("```\nab cdefghij\n```", letter * 4);
		const CodeFrame& frame = laid.layout.frames.at(0);

		CHECK(Slices(laid) == std::vector<std::string>{ "ab cdefghij" });
		CHECK(frame.content == Width("ab cdefghij"));
		CHECK(frame.MaxScroll() == frame.content - frame.body.width);
		CHECK(frame.bar.x == frame.body.x);
		CHECK(frame.bar.y == frame.body.y + frame.body.height);
		CHECK(frame.bar.width == frame.body.width);
		CHECK(frame.bar.height > 0);
		CHECK(frame.outer.y + frame.outer.height >= frame.bar.y + frame.bar.height);
	};

	TEST_CASE("a frame's thumb runs inside its bar, from the start unscrolled to the end scrolled fully, and back to its scroll")
	{
		const Laid laid = Lay("```\nabcdefghijklmnopqrstuvwxyz\n```", letter * 10);
		const CodeFrame& frame = laid.layout.frames.at(0);
		const Box start = frame.Thumb(0);
		const Box end = frame.Thumb(frame.MaxScroll());
		const Box half = frame.Thumb(frame.MaxScroll() / 2);

		CHECK(start.x > frame.bar.x);
		CHECK(start.width > 0);
		CHECK(start.width < frame.bar.width);
		CHECK(end.x + end.width < frame.bar.x + frame.bar.width);
		CHECK(end.x > start.x);
		CHECK(half.x == doctest::Approx((start.x + end.x) / 2));
		CHECK(frame.Thumb(-letter) == start);
		CHECK(frame.Thumb(frame.MaxScroll() * 2) == end);
		CHECK(frame.ScrollAt(half.x) == doctest::Approx(frame.MaxScroll() / 2));
		CHECK(frame.ScrollAt(frame.bar.x - letter * 100) == 0);
		CHECK(frame.ScrollAt(frame.bar.x + letter * 100) == frame.MaxScroll());
	};

	TEST_CASE("a frame's scroll is read by its number, zero for none or one not given")
	{
		const std::vector<float> scrolls{ 1, 2 };

		CHECK(ScrollOf(scrolls, 0) == 0);
		CHECK(ScrollOf(scrolls, 1) == 1);
		CHECK(ScrollOf(scrolls, 2) == 2);
		CHECK(ScrollOf(scrolls, 3) == 0);
		CHECK(ScrollOf({ }, 1) == 0);
	};

	TEST_CASE("a fence's language colours its pieces by token")
	{
		const Laid laid = Lay("```cpp\nint x = 1; // n\n```", wide);

		CHECK(StringOf(laid.document, laid.layout.frames.at(0).language) == "cpp");
		CHECK(PieceOf(laid, "int").token == Loom::CodeSyntax::Token::Type);
		CHECK(PieceOf(laid, "1").token == Loom::CodeSyntax::Token::Number);
		CHECK(PieceOf(laid, "// n").token == Loom::CodeSyntax::Token::Comment);

		for (size_t index = 1; index < laid.layout.pieces.size(); index++)
			CHECK(laid.layout.pieces[index].x > laid.layout.pieces[index - 1].x);
	};

	TEST_CASE("a fence with no language is one plain piece a line")
	{
		const Laid laid = Lay("```\nint x = 1;\n```", wide);

		CHECK(Slices(laid) == std::vector<std::string>{ "int x = 1;" });
		CHECK(laid.layout.pieces[0].token == Loom::CodeSyntax::Token::Plain);
	};

	TEST_CASE("an unclosed fence still lays out as a frame, an empty one a line tall")
	{
		const Laid laid = Lay("```\nx", wide);
		const Laid empty = Lay("```", wide);

		CHECK(laid.layout.frames.size() == 1);
		CHECK(Slices(laid) == std::vector<std::string>{ "x" });
		REQUIRE(empty.layout.frames.size() == 1);
		CHECK(empty.layout.pieces.empty());
		CHECK(empty.layout.frames[0].body.height == line);
	};

	TEST_CASE("code is measured by the code measure, prose by the other")
	{
		constexpr float code_scale = 2;
		const std::string text = "ab\n\n```\nab\n```";
		Laid laid{ text, Parse(text) };
		const Measure codeWidth = [](std::string_view shown) { return Width(shown) * code_scale; };

		laid.layout = LayOut(laid.text, laid.document, wide, line, indent, Width, { }, codeWidth);

		CHECK(laid.layout.frames.at(0).content == Width("ab") * code_scale);
		CHECK(OffsetAt(laid.layout, laid.document, laid.text, laid.layout.frames[0].body.x + letter * 3 + 1, laid.layout.frames[0].body.y + line / 2, line, Width, codeWidth) == text.find("ab\n```") + 2);
		CHECK(OffsetAt(laid.layout, laid.document, laid.text, letter + 1, line / 2, line, Width, codeWidth) == 1);
	};

	TEST_CASE("frames after a block that grows are laid out again")
	{
		const std::string before = "a\n\n```\nx\n```";
		const std::string after = before + "\n\n```py\nyy\n```";

		Laid extended = Lay(before, wide);
		const Document grown = Parse(after);

		Extend(extended.layout, after, grown, 1, wide, line, indent, Width);

		const Laid fresh = Lay(after, wide);

		CHECK(extended.layout.frames == fresh.layout.frames);
		CHECK(extended.layout.pieces == fresh.layout.pieces);
	};

	TEST_CASE("pieces and ornaments stay in order of y, inside the width")
	{
		const Laid laid = Lay(
			"# Title\n\nSome **bold** text that wraps across lines.\n\n- one\n  - two\n1. three\n- [x] done\n\n> quoted\n>\n> more\n\n"
			"| a | b |\n|:-|-:|\n| 1 | 2 |\n\n---\n\n```\ncode\n```\n\nend", letter * 30);

		CHECK(std::ranges::is_sorted(laid.layout.pieces, { }, &Piece::y));
		CHECK(std::ranges::is_sorted(laid.layout.ornaments, { }, &Ornament::y));

		for (const Piece& piece : laid.layout.pieces)
		{
			CAPTURE(Slice(laid, piece));
			CHECK(piece.x + Width(Slice(laid, piece)) <= letter * 30);
			CHECK(piece.y + line <= laid.layout.height);
		};
	};

	#pragma endregion

	#pragma region Containers

	TEST_CASE("a bullet's text hangs past its dot")
	{
		const Laid laid = Lay("- aaa bbb", indent + letter * 4);
		const std::vector<Ornament> bullets = OrnamentsOf(laid, OrnamentKind::Bullet);

		CHECK(Slices(laid) == std::vector<std::string>{ "aaa ", "bbb" });
		CHECK(laid.layout.pieces[0].x == indent);
		CHECK(laid.layout.pieces[1].x == indent);
		CHECK(laid.layout.pieces[1].y == line);
		REQUIRE(bullets.size() == 1);
		CHECK(bullets[0].x == 0);
		CHECK(bullets[0].y == 0);
		CHECK(bullets[0].depth == 0);
	};

	TEST_CASE("a nested bullet sits a step in and a level deeper")
	{
		const Laid laid = Lay("- a\n  - b", wide);
		const std::vector<Ornament> bullets = OrnamentsOf(laid, OrnamentKind::Bullet);

		REQUIRE(bullets.size() == 2);
		CHECK(bullets[1].x == indent);
		CHECK(bullets[1].depth == 1);
		CHECK(PieceOf(laid, "b").x == indent * 2);
		CHECK(PieceOf(laid, "b").y == line);
	};

	TEST_CASE("an item's later paragraph has no marker of its own")
	{
		const Laid laid = Lay("- a\n\n  more", wide);

		CHECK(OrnamentsOf(laid, OrnamentKind::Bullet).size() == 1);
		CHECK(PieceOf(laid, "more").x == indent);
	};

	TEST_CASE("numbers carry their item's number, with the text clear of the widest")
	{
		const Laid laid = Lay("9. a\n10. b", wide);
		const std::vector<Ornament> numbers = OrnamentsOf(laid, OrnamentKind::Number);

		REQUIRE(numbers.size() == 2);
		CHECK(numbers[0].text == 9);
		CHECK(numbers[1].text == 10);
		CHECK(PieceOf(laid, "a").x == PieceOf(laid, "b").x);
		CHECK(PieceOf(laid, "b").x >= Width("10."));
		CHECK(numbers[1].x + numbers[1].width <= PieceOf(laid, "b").x);
	};

	TEST_CASE("a task shows an empty or a ticked box")
	{
		const Laid laid = Lay("- [ ] a\n- [x] b", wide);
		const std::vector<Ornament> boxes = OrnamentsOf(laid, OrnamentKind::Box);
		const std::vector<Ornament> ticked = OrnamentsOf(laid, OrnamentKind::TickedBox);

		REQUIRE(boxes.size() == 1);
		REQUIRE(ticked.size() == 1);
		CHECK(boxes[0].y == 0);
		CHECK(ticked[0].y == line);
		CHECK(OrnamentsOf(laid, OrnamentKind::Bullet).empty());
		CHECK(PieceOf(laid, "a").x == indent);
	};

	TEST_CASE("a quote's text is indented and its bar runs unbroken past its blocks")
	{
		const Laid laid = Lay("> a\n>\n> b\n\nc", wide);
		const std::vector<Ornament> bars = OrnamentsOf(laid, OrnamentKind::QuoteBar);

		CHECK(PieceOf(laid, "a").x == indent);
		CHECK(PieceOf(laid, "b").x == indent);
		CHECK(PieceOf(laid, "c").x == 0);
		REQUIRE(!bars.empty());

		float reached = bars[0].y;

		for (const Ornament& bar : bars)
		{
			CHECK(bar.x == 0);
			CHECK(bar.y <= reached);
			reached = std::max(reached, bar.y + bar.height);
		};

		CHECK(reached >= PieceOf(laid, "b").y + line);
		CHECK(reached <= PieceOf(laid, "c").y);
	};

	TEST_CASE("separate quotes have separate bars, also in separate items")
	{
		for (const std::string_view text : { "> a\n\n> b", "- > a\n- > b" })
		{
			CAPTURE(text);
			const Laid laid = Lay(text, wide);

			for (const Ornament& bar : OrnamentsOf(laid, OrnamentKind::QuoteBar))
				CHECK((bar.y + bar.height <= PieceOf(laid, "b").y || bar.y >= PieceOf(laid, "b").y));
		};
	};

	TEST_CASE("a nested quote has a bar for each level")
	{
		const Laid laid = Lay("> > a", wide);
		const std::vector<Ornament> bars = OrnamentsOf(laid, OrnamentKind::QuoteBar);

		REQUIRE(bars.size() == 2);
		CHECK(bars[0].x != bars[1].x);
		CHECK(PieceOf(laid, "a").x == indent * 2);
	};

	#pragma endregion

	#pragma region Tables

	TEST_CASE("a table lines up its columns, aligns its cells and rules its head")
	{
		const Laid laid = Lay("| a | bb |\n|---|--:|\n| ccc | d |", wide);

		const Piece& a = PieceOf(laid, "a");
		const Piece& bb = PieceOf(laid, "bb");
		const Piece& ccc = PieceOf(laid, "ccc");
		const Piece& d = PieceOf(laid, "d");

		CHECK(a.x == ccc.x);
		CHECK(a.x > 0);
		CHECK(a.y == bb.y);
		CHECK(ccc.y > a.y);
		CHECK(ccc.y == d.y);
		CHECK(bb.x > ccc.x + Width("ccc"));
		CHECK(bb.x + Width("bb") == d.x + Width("d"));
		CHECK(OrnamentsOf(laid, OrnamentKind::TableHead).size() == 1);
		CHECK(OrnamentsOf(laid, OrnamentKind::TableLine).size() >= 6);
	};

	TEST_CASE("a centred column centres each cell's text")
	{
		const Laid laid = Lay("| aaaaa |\n|:-:|\n| b |", wide);

		CHECK(PieceOf(laid, "b").x + Width("b") / 2 == doctest::Approx(PieceOf(laid, "aaaaa").x + Width("aaaaa") / 2));
	};

	TEST_CASE("a table wider than the width wraps its cells to fit")
	{
		const Laid laid = Lay("| aaaa bbbb cccc dddd | eeee ffff gggg |\n|---|---|\n| x | y |", letter * 20);

		for (const Piece& piece : laid.layout.pieces)
		{
			CAPTURE(Slice(laid, piece));
			CHECK(piece.x + Width(Slice(laid, piece)) <= letter * 20);
		};

		CHECK(PieceOf(laid, "x").y >= line * 2);
	};

	TEST_CASE("a row is as tall as its tallest cell")
	{
		const Laid laid = Lay("| a b c | d |\n|---|---|\n| e | f |", letter * 8);

		CHECK(PieceOf(laid, "e").y > PieceOf(laid, "d").y + line);
	};

	#pragma endregion

	#pragma region Figures

	TEST_CASE("a figure takes the height it asks for, and offsets pass over it")
	{
		constexpr float figure = 100;

		const FigureHeight height = [](std::string_view, float) { return figure; };
		const Laid laid = Lay("one\n\n![a](C:/b.png)\n\ntwo", wide, height);
		const std::vector<Ornament> figures = OrnamentsOf(laid, OrnamentKind::Figure);

		REQUIRE(figures.size() == 1);
		CHECK(StringOf(laid.document, figures[0].text) == "C:/b.png");
		CHECK(figures[0].height == figure);

		const float below = PieceOf(laid, "two").y;

		CHECK(below >= figures[0].y + figure);
		CHECK(laid.layout.height >= below + line);
		CHECK(OffsetIn(laid, 0, below) == laid.text.find("two"));
		CHECK(Slices(laid) == std::vector<std::string>{ "one", "two" });
	};

	TEST_CASE("a figure with no height given takes a line")
	{
		const Laid laid = Lay("![a](C:/b.png)\ntwo", wide);

		CHECK(PieceOf(laid, "two").y == line);
		CHECK(laid.layout.height == line * 2);
	};

	TEST_CASE("a figure's height is asked with its path and the width it has")
	{
		constexpr float figure = 100;

		std::string askedPath;
		float askedWidth = 0;

		const FigureHeight height = [&askedPath, &askedWidth](
			std::string_view path,
			float width)
		{
			askedPath = path;
			askedWidth = width;

			return figure;
		};

		const Laid laid = Lay("- ![a](C:/b.png)", wide, height);
		const std::vector<Ornament> figures = OrnamentsOf(laid, OrnamentKind::Figure);

		CHECK(askedPath == "C:/b.png");
		CHECK(askedWidth == wide - indent);
		REQUIRE(figures.size() == 1);
		CHECK(figures[0].x == indent);
		CHECK(laid.layout.height == figure);
	};

	#pragma endregion

	#pragma region Links

	TEST_CASE("a label wrapped across lines links on every line")
	{
		const Laid laid = Lay("see [one two three four](https://a.com) end", narrow);

		std::vector<float> linkedLines;

		for (const Piece& piece : laid.layout.pieces)
			if (piece.link != 0)
			{
				CHECK(LinkOf(laid, piece) == "https://a.com");

				if (std::ranges::find(linkedLines, piece.y) == linkedLines.end())
					linkedLines.push_back(piece.y);
			};

		REQUIRE(linkedLines.size() >= 2);

		const Piece* const second = LinkIn(laid, letter / 2, linkedLines[1] + line / 2);

		REQUIRE(second != nullptr);
		CHECK(LinkOf(laid, *second) == "https://a.com");
	};

	TEST_CASE("a bare URL longer than a line breaks and links on every piece")
	{
		const std::string url = "https://example.com/a/very/long/path";
		const Laid laid = Lay(url, narrow);

		REQUIRE(laid.layout.pieces.size() > 2);

		for (const Piece& piece : laid.layout.pieces)
			CHECK(LinkOf(laid, piece) == url);
	};

	TEST_CASE("a link and the text beside it are separate pieces")
	{
		const Laid laid = Lay("x [a](https://a.com)[b](https://b.com) y", wide);

		CHECK(Slices(laid) == std::vector<std::string>{ "x ", "a", "b", " y" });
		CHECK(LinkOf(laid, laid.layout.pieces[0]).empty());
		CHECK(LinkOf(laid, laid.layout.pieces[1]) == "https://a.com");
		CHECK(LinkOf(laid, laid.layout.pieces[2]) == "https://b.com");
	};

	TEST_CASE("a point on plain text or off the text is on no link")
	{
		const Laid laid = Lay("x [a](https://a.com)", wide);

		CHECK(LinkIn(laid, letter / 2, line / 2) == nullptr);
		CHECK(LinkIn(laid, letter * 2.5f, line / 2) != nullptr);
		CHECK(LinkIn(laid, letter * 4, line / 2) == nullptr);
		CHECK(LinkIn(laid, letter * 2.5f, line * 1.5f) == nullptr);
	};

	#pragma endregion

	#pragma region Extend

	TEST_CASE("extending from the first changed block matches a fresh layout")
	{
		const std::string before = "First paragraph here\n\nSecond **bold** words\n\n- item\n\n> quote";
		const std::string after = before + " grown onto the end\n\n| a |\n|---|\n| b |\n\nThird one";

		Laid extended = Lay(before, letter * 12);

		const Document grown = Parse(after);
		const size_t same = (size_t)(std::ranges::mismatch(grown.blocks, extended.document.blocks).in1 - grown.blocks.begin());

		CHECK(same > 0);
		CHECK(same < grown.blocks.size());

		Extend(extended.layout, after, grown, same, letter * 12, line, indent, Width);

		const Laid fresh = Lay(after, letter * 12);

		CHECK(extended.layout.pieces == fresh.layout.pieces);
		CHECK(extended.layout.ornaments == fresh.layout.ornaments);
		CHECK(extended.layout.frames == fresh.layout.frames);
		CHECK(extended.layout.height == fresh.layout.height);
		CHECK(extended.layout.starts.size() == fresh.layout.starts.size());
	};

	TEST_CASE("extending through a reply as it streams matches a fresh layout at every step")
	{
		const std::string text = "# T\n\nwords **bold** and [a](https://a.com)\n\n- one\n  - two\n\n> q\n\n```\nx\n```\n\n| a |\n|-|\n| b |";

		Laid streamed = Lay("", letter * 12);

		for (size_t length = 1; length <= text.size(); ++length)
		{
			const std::string_view prefix = std::string_view(text).substr(0, length);
			const Document next = Parse(prefix);
			const size_t same = (size_t)(std::ranges::mismatch(next.blocks, streamed.document.blocks).in1 - next.blocks.begin());

			Extend(streamed.layout, prefix, next, next.strings == streamed.document.strings ? same : 0, letter * 12, line, indent, Width);
			streamed.document = next;

			const Laid fresh = Lay(prefix, letter * 12);

			CAPTURE(prefix);
			CHECK(streamed.layout.pieces == fresh.layout.pieces);
			CHECK(streamed.layout.ornaments == fresh.layout.ornaments);
			CHECK(streamed.layout.frames == fresh.layout.frames);
			CHECK(streamed.layout.height == fresh.layout.height);
		};
	};

	TEST_CASE("extending from zero starts over")
	{
		Laid laid = Lay("Words to wrap across lines", wide);

		Extend(laid.layout, laid.text, laid.document, 0, narrow, line, indent, Width);

		CHECK(laid.layout.pieces == Lay(laid.text, narrow).layout.pieces);
	};

	TEST_CASE("extending from the last block or past the end leaves the layout as it was")
	{
		const Laid laid = Lay("one\n\n- two three", wide);

		for (const size_t from : { laid.document.blocks.size() - 1, laid.document.blocks.size() })
		{
			Layout extended = laid.layout;

			Extend(extended, laid.text, laid.document, from, wide, line, indent, Width);

			CHECK(extended.pieces == laid.layout.pieces);
			CHECK(extended.ornaments == laid.layout.ornaments);
			CHECK(extended.frames == laid.layout.frames);
			CHECK(extended.starts.size() == laid.layout.starts.size());
			CHECK(extended.height == laid.layout.height);
		};
	};

	#pragma endregion
};

TEST_SUITE("OffsetAt")
{
	const std::string text = "aaa bbb ccc";

	TEST_CASE("a point lands on the nearest letter of its line")
	{
		const Laid laid = Lay(text, narrow);

		CHECK(OffsetIn(laid, letter * 1.2f, line / 2) == 1);
		CHECK(OffsetIn(laid, letter * 1.8f, line / 2) == 2);
		CHECK(OffsetIn(laid, letter * 1.2f, line * 1.5f) == 9);
	};

	TEST_CASE("past a line's end lands on its end")
	{
		CHECK(OffsetIn(Lay(text, narrow), letter * 50, line * 1.5f) == text.size());
	};

	TEST_CASE("above and below land on the ends")
	{
		const Laid laid = Lay(text, narrow);

		CHECK(OffsetIn(laid, 0, -line) == 0);
		CHECK(OffsetIn(laid, 0, line * 9) == 8);
	};

	TEST_CASE("a point on text shown in place of its source lands before or after the source")
	{
		const Laid laid = Lay("a &amp; b", wide);

		CHECK(OffsetIn(laid, letter * 2.2f, line / 2) == 2);
		CHECK(OffsetIn(laid, letter * 2.8f, line / 2) == 7);
	};

	TEST_CASE("a point after marked text counts its hidden markers")
	{
		const Laid laid = Lay("a **b** c", wide);

		CHECK(OffsetIn(laid, letter * 3, line / 2) == laid.text.find(" c"));
	};

	TEST_CASE("a point left of a lower line lands on that line's start, not the text's")
	{
		CHECK(OffsetIn(Lay(text, narrow), -letter, line * 1.5f) == text.find("ccc"));
	};

	TEST_CASE("a point between blocks lands on the nearer line")
	{
		const Laid laid = Lay("aaa\n\nbbb", wide);
		const float bottom = PieceOf(laid, "aaa").y + line;
		const float top = PieceOf(laid, "bbb").y;

		CHECK(OffsetIn(laid, letter * 1.2f, bottom + (top - bottom) / 4) == 1);
		CHECK(OffsetIn(laid, letter * 1.2f, top - (top - bottom) / 4) == laid.text.find("bbb") + 1);
	};

	TEST_CASE("a point in a table cell beside a taller one lands in its own cell")
	{
		const Laid laid = Lay("| a b c | d |\n|---|---|\n| e | f |", letter * 8);
		const Piece& d = PieceOf(laid, "d");

		CHECK(OffsetIn(laid, d.x + letter * 0.8f, d.y + line / 2) == laid.text.find("d") + 1);
	};

	TEST_CASE("a point in a scrolled frame lands on the letter shown under it")
	{
		const Laid laid = Lay("```\nabcdefghij\n```", letter * 6);
		const CodeFrame& frame = laid.layout.frames.at(0);
		const size_t first = laid.text.find('a');
		const float onLine = frame.body.y + line / 2;
		const std::vector<float> scrolls{ letter * 3 };

		CHECK(OffsetAt(laid.layout, laid.document, laid.text, frame.body.x + letter + 1, onLine, line, Width, { }, scrolls) == first + 4);
		CHECK(OffsetIn(laid, frame.body.x + letter + 1, onLine) == first + 1);
	};

	TEST_CASE("a point past a frame's edge lands on the letter at that edge")
	{
		const Laid laid = Lay("```\nabcdefghij\n```", letter * 6);
		const CodeFrame& frame = laid.layout.frames.at(0);
		const size_t first = laid.text.find('a');
		const float onLine = frame.body.y + line / 2;
		const std::vector<float> scrolls{ letter * 3 };
		const size_t shownLetters = (size_t)(frame.body.width / letter + 0.5f);

		CHECK(OffsetAt(laid.layout, laid.document, laid.text, -letter * 10, onLine, line, Width, { }, scrolls) == first + 3);
		CHECK(OffsetAt(laid.layout, laid.document, laid.text, letter * 100, onLine, line, Width, { }, scrolls) == first + 3 + shownLetters);
		CHECK(OffsetIn(laid, letter * 100, onLine) == first + shownLetters);
	};

	TEST_CASE("a point anywhere on a frame's header lands on the start of its code")
	{
		const Laid laid = Lay("a\n\n```\nbc\n```", wide);
		const CodeFrame& frame = laid.layout.frames.at(0);
		const size_t start = laid.text.find("bc");

		CHECK(OffsetIn(laid, frame.body.x + letter + 1, frame.header.y + frame.header.height - 1) == start);
		CHECK(OffsetIn(laid, frame.header.x + frame.header.width - 1, frame.header.y) == start);
	};

	TEST_CASE("nothing laid out is offset zero")
	{
		CHECK(OffsetAt(Layout{ }, Document{ }, "", 0, 0, line, Width) == 0);
	};
};

TEST_SUITE("OnText")
{
	const std::string text = "aaa bbb ccc";
	const std::string bullet = "- aaa bbb";
	constexpr float first_line = line / 2;
	constexpr float second_line = line * 1.5f;
	constexpr float first_text = letter * 8;
	constexpr float short_end = letter * 3;
	constexpr float before_bullet_text = indent - 1;
	constexpr float on_bullet = 1;

	TEST_CASE("a point on a word is on text")
	{
		const Laid laid = Lay(text, narrow);

		CHECK(OnTextIn(laid, letter * 1.5f, first_line));
		CHECK(OnTextIn(laid, letter * 1.5f, second_line));
	};

	TEST_CASE("a point past the end of a short line is not on text")
	{
		const Laid laid = Lay(text, narrow);

		CHECK_FALSE(OnTextIn(laid, first_text + letter, first_line));
		CHECK_FALSE(OnTextIn(laid, short_end + letter, second_line));
	};

	TEST_CASE("a point below the last line or above the first is not on text")
	{
		const Laid laid = Lay(text, narrow);

		CHECK_FALSE(OnTextIn(laid, letter, line * 2 + 1));
		CHECK_FALSE(OnTextIn(laid, letter, -1));
	};

	TEST_CASE("a point left of a bullet's text, or on the bullet, is not on text")
	{
		const Laid laid = Lay(bullet, indent + letter * 4);

		CHECK_FALSE(OnTextIn(laid, before_bullet_text, first_line));
		CHECK_FALSE(OnTextIn(laid, on_bullet, first_line));
		CHECK(OnTextIn(laid, indent + letter, first_line));
	};

	TEST_CASE("a point on a rule, a frame's header or a frame's margin is not on text")
	{
		const Laid laid = Lay("a\n\n---\n\n```\nb\n```", wide);
		const CodeFrame& frame = laid.layout.frames.at(0);
		const float onB = PieceOf(laid, "b").y + line / 2;

		CHECK_FALSE(OnTextIn(laid, letter, OrnamentsOf(laid, OrnamentKind::Rule).at(0).y + line / 2));
		CHECK_FALSE(OnTextIn(laid, frame.body.x + letter * 5, onB));
		CHECK_FALSE(OnTextIn(laid, frame.body.x / 2, onB));
		CHECK_FALSE(OnTextIn(laid, frame.copy.x + 1, frame.header.y + 1));
		CHECK_FALSE(OnTextIn(laid, frame.header.x + 1, frame.header.y + 1));
		CHECK(OnTextIn(laid, frame.body.x + letter / 2, onB));
	};

	TEST_CASE("code scrolled out of its frame is not on text, and code scrolled into it is")
	{
		const Laid laid = Lay("```\nabcdefghij\n```", letter * 6);
		const CodeFrame& frame = laid.layout.frames.at(0);
		const float onLine = frame.body.y + line / 2;
		const std::vector<float> scrolls{ letter * 3 };

		CHECK(OnText(laid.layout, laid.document, laid.text, frame.body.x + 1, onLine, line, Width, { }, scrolls));
		CHECK_FALSE(OnText(laid.layout, laid.document, laid.text, frame.body.x - 1, onLine, line, Width, { }, scrolls));
		CHECK_FALSE(OnText(laid.layout, laid.document, laid.text, frame.body.x + frame.body.width + 1, onLine, line, Width));
	};

	TEST_CASE("nothing laid out has no text")
	{
		CHECK_FALSE(OnText(Layout{ }, Document{ }, "", 0, 0, line, Width));
	};
};

TEST_SUITE("InputLines")
{
	TEST_CASE("empty text is one row")
	{
		CHECK(InputLines("", Rows(row_bytes)) == 1);
	};

	TEST_CASE("a short line is one row")
	{
		CHECK(InputLines("abc", Rows(row_bytes)) == 1);
	};

	TEST_CASE("a trailing newline starts a new row")
	{
		CHECK(InputLines("abc\n", Rows(row_bytes)) == 2);
		CHECK(InputLines("\n", Rows(row_bytes)) == 2);
	};

	TEST_CASE("consecutive newlines each add a row")
	{
		CHECK(InputLines("a\n\nb", Rows(row_bytes)) == 3);
		CHECK(InputLines("\n\n\n", Rows(row_bytes)) == 4);
		CHECK(InputLines("a\n\n", Rows(row_bytes)) == 3);
	};

	TEST_CASE("a line exactly the row width is one row, one byte over is two")
	{
		CHECK(InputLines("abcde", Rows(row_bytes)) == 1);
		CHECK(InputLines("abcdef", Rows(row_bytes)) == 2);
	};

	TEST_CASE("a long line spans as many rows as it needs")
	{
		CHECK(InputLines("abcdefghijklmno", Rows(row_bytes)) == 3);
		CHECK(InputLines("abcdefghijklmnop", Rows(row_bytes)) == 4);
	};

	TEST_CASE("newlines and wrapping add up")
	{
		CHECK(InputLines("abcdefg\nhi\n\nabcdefghijk\n", Rows(row_bytes)) == 2 + 1 + 1 + 3 + 1);
	};

	TEST_CASE("each line is wrapped on its own")
	{
		std::vector<std::string> seen;

		const Wrap record = [&seen](std::string_view text)
		{
			seen.emplace_back(text);

			return text.size();
		};

		CHECK(InputLines("ab\n\ncd", record) == 3);
		CHECK(seen == std::vector<std::string>{ "ab", "cd" });
	};
};

TEST_SUITE("MoveRow")
{
	constexpr float wide = 30;
	constexpr float narrow = 5;
	constexpr size_t past_the_text = 100;

	const Wrap wrap = Rows(row_bytes);

	// 'w' is wide and 'h' narrow, so x falls between the positions of a row.
	float Uneven(std::string_view text)
	{
		float width = 0;

		for (const char character : text)
			width += character == 'w' ? wide : character == 'h' ? narrow : letter;

		return width;
	};

	InputCaret Move(
		std::string_view text,
		InputCaret caret,
		RowStep step,
		float goal = own_x,
		const Measure& measure = Width)
	{
		return MoveRow(text, caret, step, wrap, measure, goal);
	};

	TEST_CASE("up on the top row goes to the start")
	{
		const InputCaret start{ 0, false };

		CHECK(Move("abcd\nefgh", { 2, false }, RowStep::Up) == start);
		CHECK(Move("abcd\nefgh", { 4, false }, RowStep::Up) == start);
		CHECK(Move("abcd\nefgh", { 0, false }, RowStep::Up) == start);
		CHECK(Move("abc", { 2, false }, RowStep::Up) == start);
		CHECK(Move("abc", { 3, false }, RowStep::Up) == start);
		CHECK(Move("", { 0, false }, RowStep::Up) == start);
	};

	TEST_CASE("up from a lower row lands at the same x on the row above")
	{
		CHECK(Move("abcd\nefgh", { 7, false }, RowStep::Up) == InputCaret{ 2, false });
		CHECK(Move("abcd\nefgh\nijkl", { 12, false }, RowStep::Up) == InputCaret{ 7, false });
		CHECK(Move("abcd\nefgh", { 5, false }, RowStep::Up) == InputCaret{ 0, false });
	};

	TEST_CASE("up onto a shorter row lands at its end, before the newline")
	{
		CHECK(Move("ab\ncdefg", { 7, false }, RowStep::Up) == InputCaret{ 2, false });
		CHECK(Move("abc\ndefgh", { 8, false }, RowStep::Up) == InputCaret{ 3, false });
	};

	TEST_CASE("up across wrapped rows")
	{
		CHECK(Move("abcdefghij", { 7, false }, RowStep::Up) == InputCaret{ 2, false });
		CHECK(Move("abcdefghijklm", { 12, false }, RowStep::Up) == InputCaret{ 7, false });
	};

	TEST_CASE("up onto an empty row")
	{
		CHECK(Move("ab\n\ncd", { 5, false }, RowStep::Up) == InputCaret{ 3, false });
		CHECK(Move("ab\n\ncd", { 3, false }, RowStep::Up) == InputCaret{ 0, false });
	};

	TEST_CASE("up lands on the nearer position, not the one before the caret's x")
	{
		CHECK(Move("wa\nbb", { 5, false }, RowStep::Up, own_x, Uneven) == InputCaret{ 1, false });
	};

	TEST_CASE("up between two equally near positions lands on the earlier")
	{
		CHECK(Move("aw\nhhhhh", { 8, false }, RowStep::Up, own_x, Uneven) == InputCaret{ 1, false });
	};

	TEST_CASE("down between two equally near positions lands on the earlier")
	{
		CHECK(Move("hhhhh\naw", { 5, false }, RowStep::Down, own_x, Uneven) == InputCaret{ 7, false });
	};

	TEST_CASE("a caret at a wrap boundary is at the start of the next row unless trailing")
	{
		const std::string text = "abcdefghij";

		CHECK(Move(text, { 5, false }, RowStep::Up) == InputCaret{ 0, false });
		CHECK(Move(text, { 5, true }, RowStep::Up) == InputCaret{ 0, false });
		CHECK(Move(text, { 5, false }, RowStep::Down) == InputCaret{ 10, false });
		CHECK(Move(text, { 5, true }, RowStep::Down) == InputCaret{ 10, false });
	};

	TEST_CASE("a trailing flag away from a wrap boundary changes nothing")
	{
		CHECK(Move("abcdefghij", { 7, true }, RowStep::Up) == InputCaret{ 2, false });
		CHECK(Move("abcdefghij", { 2, true }, RowStep::Down) == InputCaret{ 7, false });
	};

	TEST_CASE("landing at the end of a wrapped row is trailing")
	{
		CHECK(Move("abcdefghij", { 10, false }, RowStep::Up) == InputCaret{ 5, true });
		CHECK(Move("abcdefghij", { 10, true }, RowStep::Up) == InputCaret{ 5, true });
		CHECK(Move("abcdefghijklm", { 5, true }, RowStep::Down) == InputCaret{ 10, true });
	};

	TEST_CASE("landing at the end of a row that ends in a newline or the text is not trailing")
	{
		CHECK_FALSE(Move("abc\ndefgh", { 8, false }, RowStep::Up).trailing);
		CHECK_FALSE(Move("abcd\nef", { 3, false }, RowStep::Down).trailing);
		CHECK_FALSE(Move("abcdefghijklm", { 9, false }, RowStep::Down).trailing);
	};

	TEST_CASE("a goal overrides the caret's own x")
	{
		constexpr float three_letters = letter * 3;
		constexpr float far_right = letter * 100;

		CHECK(Move("abcd\nefgh", { 5, false }, RowStep::Up, three_letters) == InputCaret{ 3, false });
		CHECK(Move("abcd\nefgh", { 8, false }, RowStep::Up, 0) == InputCaret{ 0, false });
		CHECK(Move("abcd\nefgh", { 5, false }, RowStep::Up, far_right) == InputCaret{ 4, false });
		CHECK(Move("abcd\nefgh", { 8, false }, RowStep::Down, three_letters) == InputCaret{ 9, false });
		CHECK(Move("abcd\nefgh\nij", { 0, false }, RowStep::Down, three_letters) == InputCaret{ 8, false });
	};

	TEST_CASE("code points are never split")
	{
		const std::string text = "\xC3\xA9\xC3\xA9\nab";

		CHECK(Move(text, { 7, false }, RowStep::Up) == InputCaret{ 4, false });
		CHECK(Move(text, { 6, false }, RowStep::Up) == InputCaret{ 2, false });
		CHECK(Move(text, { 6, false }, RowStep::Up, letter * 1.5f) == InputCaret{ 2, false });
		CHECK(Move(text, { 2, false }, RowStep::Down) == InputCaret{ 6, false });
		CHECK(Move(text, { 4, false }, RowStep::Down) == InputCaret{ 7, false });
		CHECK(Move("ab\n\xC3\xA9\xC3\xA9", { 1, false }, RowStep::Down) == InputCaret{ 5, false });
	};

	TEST_CASE("down from the bottom row goes to the end of the text")
	{
		CHECK(Move("abc\ndef", { 5, false }, RowStep::Down) == InputCaret{ 7, false });
		CHECK(Move("abc", { 1, false }, RowStep::Down) == InputCaret{ 3, false });
		CHECK(Move("abc", { 3, false }, RowStep::Down) == InputCaret{ 3, false });
		CHECK(Move("", { 0, false }, RowStep::Down) == InputCaret{ 0, false });
		CHECK(Move("ab\n", { 3, false }, RowStep::Down) == InputCaret{ 3, false });
		CHECK(Move("abcdefghij", { 7, false }, RowStep::Down) == InputCaret{ 10, false });
	};

	TEST_CASE("down from an upper row lands at the same x on the row below")
	{
		CHECK(Move("abcd\nefgh", { 2, false }, RowStep::Down) == InputCaret{ 7, false });
		CHECK(Move("abcd\nefgh\nijkl", { 2, false }, RowStep::Down) == InputCaret{ 7, false });
		CHECK(Move("abcd\nefgh", { 0, false }, RowStep::Down) == InputCaret{ 5, false });
	};

	TEST_CASE("down onto a shorter row lands at its end")
	{
		CHECK(Move("abcd\nef", { 3, false }, RowStep::Down) == InputCaret{ 7, false });
		CHECK(Move("abcd\nef\ngh", { 4, false }, RowStep::Down) == InputCaret{ 7, false });
	};

	TEST_CASE("down across wrapped rows")
	{
		CHECK(Move("abcdefghij", { 2, false }, RowStep::Down) == InputCaret{ 7, false });
		CHECK(Move("abcdefghijklm", { 3, false }, RowStep::Down) == InputCaret{ 8, false });
		CHECK(Move("abcdefghijklm", { 8, false }, RowStep::Down) == InputCaret{ 13, false });
	};

	TEST_CASE("down onto the empty row after a trailing newline")
	{
		CHECK(Move("ab\n", { 1, false }, RowStep::Down) == InputCaret{ 3, false });
		CHECK(Move("ab\n\ncd", { 1, false }, RowStep::Down) == InputCaret{ 3, false });
	};

	TEST_CASE("a caret past the text is clamped")
	{
		CHECK(Move("abcd\nefgh", { past_the_text, false }, RowStep::Up) == InputCaret{ 4, false });
		CHECK(Move("abcd\nefgh", { past_the_text, false }, RowStep::Down) == InputCaret{ 9, false });
		CHECK(Move("abc", { past_the_text, false }, RowStep::Up) == InputCaret{ 0, false });
		CHECK(Move("", { past_the_text, false }, RowStep::Down) == InputCaret{ 0, false });
	};
};
