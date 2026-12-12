#pragma once

#include <cstdint>
#include <string>
#include <string_view>
#include <vector>


/**
* Loom::Markdown
* - GitHub-flavoured markdown read by md4c into a document of leaf blocks, each
*   naming the quotes and list items it sits in
* - Text stays in the source: a run is a range of it, so selecting and copying
*   work on what was written. Text md4c makes up (entities, line ends in code)
*   is kept in the document's strings
* - Unclosed markup stays as text, so a reply reads sensibly while it streams in
*/
namespace Loom::Markdown
{
	using Marks = uint16_t;

	namespace Mark
	{
		inline constexpr Marks none = 0;
		inline constexpr Marks strong = 1 << 0;
		inline constexpr Marks emphasis = 1 << 1;
		inline constexpr Marks strike = 1 << 2;
		inline constexpr Marks code = 1 << 3;
		inline constexpr Marks fence = 1 << 4;
		inline constexpr Marks heading = 1 << 5;
		inline constexpr Marks added = 1 << 6;
		inline constexpr Marks removed = 1 << 7;
		// A line break, with no text: what follows starts a new line.
		inline constexpr Marks lineBreak = 1 << 8;
	};

	// One past an index into Document::strings, so zero is none.
	using StringRef = uint32_t;

	struct Run
	{
		uint32_t begin = 0;
		uint32_t end = 0;
		Marks marks = Mark::none;
		// The link's destination.
		StringRef link = 0;
		// Text shown in place of the source bytes, which then only place it.
		StringRef shown = 0;

		bool operator==(const Run&) const = default;
	};

	enum class ContainerKind : uint8_t
	{
		Quote,
		Bullet,
		Ordered,
		Task,
	};

	struct Container
	{
		ContainerKind kind = ContainerKind::Quote;
		// An ordered item's number.
		uint32_t number = 0;
		// A task item that is ticked.
		bool checked = false;
		// The block is the first in it, so an item's carries its marker.
		bool marker = false;
		// An ordered list's largest number, so its items' numbers line up.
		uint32_t widest = 0;

		bool operator==(const Container&) const = default;
	};

	enum class BlockKind : uint8_t
	{
		Paragraph,
		Heading,
		Code,
		Rule,
		Table,
		Figure,
	};

	enum class Align : uint8_t
	{
		Default,
		Left,
		Centre,
		Right,
	};

	struct Cell
	{
		std::vector<Run> runs;

		bool operator==(const Cell&) const = default;
	};

	struct Block
	{
		BlockKind kind = BlockKind::Paragraph;
		// A heading's level, 1 to 6.
		uint8_t level = 0;
		// A gap above it: not for the first block, nor between the blocks of a tight list.
		bool spaced = false;
		// Outermost first.
		std::vector<Container> containers;
		// A paragraph's or heading's text. A code block's lines, one run each without its line end. A figure's whole ![caption](path).
		std::vector<Run> runs;
		// A figure's file.
		StringRef path = 0;
		// A code block's language, the first word after its fence.
		StringRef language = 0;
		std::vector<Align> columns;
		// A table's rows, each a cell for every column.
		std::vector<std::vector<Cell>> rows;
		uint32_t headRows = 0;

		bool operator==(const Block&) const = default;
	};

	struct Document
	{
		std::vector<Block> blocks;
		std::vector<std::string> strings;

		bool operator==(const Document&) const = default;
	};

	Document Parse(std::string_view text);

	// One paragraph a line, nothing marked up. With diff, lines starting + or - are marked added or removed.
	Document Lines(std::string_view text, bool diff);

	// A string the document holds, empty for none.
	std::string_view StringOf(const Document& document, StringRef ref);

	// What a run shows: its own text, or what stands in for it.
	std::string_view Shown(const Document& document, std::string_view text, const Run& run);

	// The text a code block holds, its lines joined by newlines, with no fence and no trailing newline.
	std::string CodeOf(
		const Document& document,
		std::string_view text,
		const Block& block);

	// Whether url is http or https, the only links a click opens.
	bool IsWebUrl(std::string_view url);

	// A figure's file from its link, file:/// links decoded.
	std::string FigureFile(std::string_view link);

	// The files of the figures in text.
	std::vector<std::string> FigurePaths(std::string_view text);
};
