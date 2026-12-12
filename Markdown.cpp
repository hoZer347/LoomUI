#include "Markdown.h"

#include "Images.h"
#include "Text.h"

extern "C"
{
#include "External/md4c/entity.h"
}
#include "External/md4c/md4c.h"

#include <algorithm>
#include <cctype>
#include <charconv>
#include <unordered_map>


namespace Loom::Markdown
{
	namespace
	{
		constexpr std::string_view figure_open = "![";
		constexpr std::string_view file_scheme = "file:///";
		constexpr std::string_view http_scheme = "http://";
		constexpr std::string_view https_scheme = "https://";
		constexpr std::string_view footnote_open = "[^";
		constexpr std::string_view admonition_open = "[!";
		constexpr std::string_view replacement = "\xEF\xBF\xBD";
		constexpr size_t tab_columns = 4;
		constexpr size_t fence_length = 3;
		constexpr char mask_letter = 'a';
		constexpr unsigned parser_flags = MD_DIALECT_GITHUB | MD_FLAG_NOHTML | MD_FLAG_HARD_SOFT_BREAKS;
		constexpr unsigned char delete_control = 0x7F;
		constexpr size_t escape_length = 3;
		constexpr int hex = 16;
		constexpr int decimal = 10;
		constexpr char32_t max_code_point = 0x10FFFF;
		constexpr char32_t surrogate_first = 0xD800;
		constexpr char32_t surrogate_last = 0xDFFF;

		void AppendUtf8(std::string& text, char32_t point)
		{
			constexpr char32_t one_byte = 0x80;
			constexpr char32_t two_bytes = 0x800;
			constexpr char32_t three_bytes = 0x10000;
			constexpr int six = 6;
			constexpr int twelve = 12;
			constexpr int eighteen = 18;
			constexpr unsigned continuation = 0x80;
			constexpr unsigned continuation_mask = 0x3F;

			if (point < one_byte)
				text += (char)point;
			else if (point < two_bytes)
			{
				text += (char)(0xC0 | (point >> six));
				text += (char)(continuation | (point & continuation_mask));
			}
			else if (point < three_bytes)
			{
				text += (char)(0xE0 | (point >> twelve));
				text += (char)(continuation | ((point >> six) & continuation_mask));
				text += (char)(continuation | (point & continuation_mask));
			}
			else
			{
				text += (char)(0xF0 | (point >> eighteen));
				text += (char)(continuation | ((point >> twelve) & continuation_mask));
				text += (char)(continuation | ((point >> six) & continuation_mask));
				text += (char)(continuation | (point & continuation_mask));
			};
		};

		// What an entity such as &amp; or &#x41; stands for, empty when unknown.
		std::string DecodeEntity(std::string_view source)
		{
			if (source.size() < 3 || source.front() != '&' || source.back() != ';')
				return { };

			const std::string_view name = source.substr(1, source.size() - 2);

			if (name[0] != '#')
			{
				const ENTITY* const found = entity_lookup(source.data(), source.size());

				if (found == nullptr)
					return { };

				std::string text;

				for (const unsigned point : found->codepoints)
					if (point != 0)
						AppendUtf8(text, point);

				return text;
			};

			const bool isHex = name.size() > 1 && (name[1] == 'x' || name[1] == 'X');
			const std::string_view digits = name.substr(isHex ? 2 : 1);
			unsigned long long value = 0;

			if (digits.empty()
				|| std::from_chars(digits.data(), digits.data() + digits.size(), value, isHex ? hex : decimal).ptr != digits.data() + digits.size())
				return { };

			if (value > max_code_point)
				return { };

			const char32_t point = (char32_t)value;

			if (point == 0 || (point >= surrogate_first && point <= surrogate_last))
				return std::string(replacement);

			std::string text;
			AppendUtf8(text, point);

			return text;
		};

		size_t WebSchemeLength(std::string_view text)
		{
			if (Text::StartsWithNoCase(text, https_scheme))
				return https_scheme.size();

			return Text::StartsWithNoCase(text, http_scheme) ? http_scheme.size() : 0;
		};

		#pragma region Figures

		// The closing bracket of a link whose destination starts at begin. Paths
		// hold spaces, and parentheses as long as they pair up.
		size_t DestinationEnd(std::string_view text, size_t begin, size_t end)
		{
			int depth = 0;

			for (size_t at = begin; at < end; at++)
			{
				if (text[at] == '(')
					depth++;
				else if (text[at] == ')' && depth-- == 0)
					return at;
			};

			return std::string_view::npos;
		};

		// The closing bracket of the label opened at open, nesting brackets.
		size_t LabelEnd(std::string_view text, size_t open, size_t end)
		{
			int depth = 0;

			for (size_t at = open + 1; at < end; at++)
			{
				if (text[at] == '[')
					depth++;
				else if (text[at] == ']' && depth-- == 0)
					return at;
			};

			return std::string_view::npos;
		};

		// An ![caption](path) of a local image file, whose destination md4c could not read.
		struct Figure
		{
			size_t begin = 0;
			size_t end = 0;
			size_t destination = 0;
			size_t destinationEnd = 0;
			size_t pathBegin = 0;
			size_t pathEnd = 0;
		};

		std::vector<Figure> FindFigures(std::string_view text)
		{
			std::vector<Figure> figures;

			for (size_t at = text.find(figure_open); at != std::string_view::npos; at = text.find(figure_open, at))
			{
				const size_t newline = text.find('\n', at);
				const size_t lineEnd = newline == std::string_view::npos ? text.size() : newline;
				const size_t label = LabelEnd(text, at + 1, lineEnd);
				at += figure_open.size();

				if (label == std::string_view::npos || label + 1 >= lineEnd || text[label + 1] != '(')
					continue;

				Figure figure;
				figure.begin = at - figure_open.size();
				figure.destination = label + 2;
				figure.destinationEnd = DestinationEnd(text, figure.destination, lineEnd);

				if (figure.destinationEnd == std::string_view::npos)
					continue;

				figure.end = figure.destinationEnd + 1;
				figure.pathBegin = figure.destination;
				figure.pathEnd = figure.destinationEnd;

				if (figure.pathBegin < figure.pathEnd && text[figure.pathBegin] == '<' && text[figure.pathEnd - 1] == '>')
				{
					figure.pathBegin++;
					figure.pathEnd--;
				};

				const std::string path = FigureFile(text.substr(figure.pathBegin, figure.pathEnd - figure.pathBegin));

				if (!Text::IsLocalDrivePath(path) || !Images::IsImageFile(path))
					continue;

				figures.push_back(figure);
				at = figure.end;
			};

			return figures;
		};

		#pragma endregion

		struct Trail
		{
			uint32_t id = 0;
			bool listLike = false;
			bool tight = false;
		};

		struct Level
		{
			uint32_t id = 0;
			// A list or an item of one: tight ones keep their blocks together.
			bool listLike = false;
			bool tight = false;
			bool ordered = false;
			// A footnote section numbers its definitions like an ordered list.
			bool footnotes = false;
			uint32_t next = 0;
			// Where its items' containers sit in a block's, and the first block made inside it.
			size_t depth = 0;
			size_t firstBlock = 0;
			bool hasContainer = false;
			bool used = false;
			Container container;
		};

		struct Span
		{
			Marks marks = Mark::none;
			StringRef link = 0;
		};

		struct CodeLine
		{
			bool any = false;
			bool open = false;
			uint32_t begin = 0;
			uint32_t end = 0;
			std::string text;
		};

		bool Joined(const std::vector<Trail>& before, const std::vector<Trail>& after)
		{
			size_t common = 0;

			while (common < before.size() && common < after.size() && before[common].id == after[common].id)
				common++;

			if (common == 0 || !before[common - 1].listLike || !before[common - 1].tight)
				return false;

			const auto tight = [](const Trail& trail) { return trail.listLike && trail.tight; };

			return std::all_of(before.begin() + common, before.end(), tight)
				&& std::all_of(after.begin() + common, after.end(), tight);
		};

		std::string TitleCase(std::string_view type)
		{
			std::string title(type);

			if (!title.empty())
				title[0] = (char)std::toupper((unsigned char)title[0]);

			return title;
		};

		bool EqualNoCase(std::string_view left, std::string_view right)
		{
			return std::ranges::equal(left, right,
				[](char a, char b) { return std::tolower((unsigned char)a) == std::tolower((unsigned char)b); });
		};

		struct Builder
		{
			std::string_view text;
			const char* base = nullptr;
			std::vector<Figure> figures;
			Document document;
			std::unordered_map<std::string, StringRef> interned;

			std::vector<Level> levels;
			uint32_t levelIds = 0;
			std::vector<Trail> previous;

			bool leafOpen = false;
			Block leaf;
			std::vector<Run>* sink = nullptr;
			Marks base_marks = Mark::none;
			Marks marks = Mark::none;
			StringRef link = 0;
			std::vector<Span> spans;
			uint32_t cursor = 0;
			// The open code block's fence character, or 0 for none or an indented one.
			char fenceChar = 0;
			CodeLine codeLine;
			bool inHead = false;

			// Alt text of a figure is not shown: the figure stands for it.
			bool figureOpen = false;
			// The open leaf is the rest of a paragraph a figure split.
			bool split = false;
			// The next block goes on from the last one, with no gap, as part of one paragraph.
			bool continuing = false;
			const Figure* figure = nullptr;

			StringRef Intern(std::string_view value)
			{
				const auto found = interned.find(std::string(value));

				if (found != interned.end())
					return found->second;

				document.strings.emplace_back(value);
				const StringRef ref = (StringRef)document.strings.size();
				interned.emplace(std::string(value), ref);

				return ref;
			};

			bool InBuffer(const char* at) const
			{
				return at >= base && at < base + text.size();
			};

			uint32_t OffsetOf(const char* at) const
			{
				return (uint32_t)(at - base);
			};

			std::string Attribute(const MD_ATTRIBUTE& attribute) const
			{
				std::string value;

				for (size_t part = 0; part < attribute.size && attribute.substr_offsets[part] < attribute.size; part++)
				{
					const std::string_view piece(
						attribute.text + attribute.substr_offsets[part],
						attribute.substr_offsets[part + 1] - attribute.substr_offsets[part]);

					if (attribute.substr_types[part] == MD_TEXT_ENTITY)
					{
						const std::string decoded = DecodeEntity(piece);
						value += decoded.empty() ? piece : std::string_view(decoded);
					}
					else if (attribute.substr_types[part] == MD_TEXT_NULLCHAR)
						value += replacement;
					else
						value += piece;
				};

				return value;
			};

			#pragma region Blocks

			void Emit(Block block)
			{
				std::vector<Trail> trail;

				for (Level& level : levels)
				{
					trail.push_back({ level.id, level.listLike, level.tight });

					if (!level.hasContainer)
						continue;

					Container container = level.container;
					container.marker = !level.used;
					level.used = true;
					block.containers.push_back(container);
				};

				block.spaced = !document.blocks.empty()
					&& !continuing
					&& !Joined(previous, trail);
				continuing = false;
				previous = std::move(trail);
				document.blocks.push_back(std::move(block));
			};

			void BeginLeaf(BlockKind kind, uint8_t level)
			{
				leaf = { };
				leaf.kind = kind;
				leaf.level = level;
				leafOpen = true;
				sink = &leaf.runs;
				codeLine = { };
				split = false;
				continuing = false;
			};

			void BeginBlock(BlockKind kind, uint8_t level, Marks own)
			{
				FinishLeaf();
				BeginLeaf(kind, level);
				base_marks = own;
				marks = own;
			};

			void EnsureLeaf()
			{
				if (!leafOpen)
					BeginBlock(BlockKind::Paragraph, 0, Mark::none);
			};

			size_t ColumnOf(size_t at) const
			{
				const size_t newline = at == 0 ? std::string_view::npos : text.rfind('\n', at - 1);
				size_t column = 0;

				for (size_t place = newline == std::string_view::npos ? 0 : newline + 1; place < at; place++)
					column = text[place] == '\t' ? (column + tab_columns) / tab_columns * tab_columns : column + 1;

				return column;
			};

			size_t NextLineEnd(size_t from) const
			{
				const size_t newline = text.find('\n', from);

				if (newline == std::string_view::npos)
					return text.size();

				return std::min(text.find_first_of("\r\n", newline + 1), text.size());
			};

			// Where the blanks taking indent columns before at start, or npos if they don't add up to it.
			size_t IndentStart(
				size_t at,
				size_t indent) const
			{
				const size_t column = ColumnOf(at);

				for (size_t start = at; ; start--)
				{
					const size_t reach = column - ColumnOf(start);

					if (reach == indent)
						return start;

					if (reach > indent
						|| start == 0
						|| (text[start - 1] != ' ' && text[start - 1] != '\t'))
						return std::string_view::npos;
				};
			};

			void FlushCodeLine()
			{
				Run run;
				run.marks = Mark::fence;
				run.begin = codeLine.any ? codeLine.begin : (uint32_t)NextLineEnd(cursor);
				run.end = codeLine.any ? codeLine.end : run.begin;

				const size_t indent = codeLine.text.size() - (run.end - run.begin);
				const bool blank = codeLine.text.find_first_not_of(' ') >= indent;
				const size_t start = blank ? IndentStart(run.begin, indent) : std::string_view::npos;

				if (start != std::string_view::npos
					&& codeLine.text.substr(indent) == text.substr(run.begin, run.end - run.begin))
					run.begin = (uint32_t)start;
				else if (codeLine.text != text.substr(run.begin, run.end - run.begin))
					run.shown = Intern(codeLine.text);

				leaf.runs.push_back(run);
				cursor = std::max(cursor, run.end);
				codeLine = { };
			};

			void EnterCode(const MD_BLOCK_CODE_DETAIL& detail)
			{
				BeginBlock(BlockKind::Code, 0, Mark::fence);
				fenceChar = detail.fence_char;

				if (const std::string language = Attribute(detail.lang); !language.empty())
					leaf.language = Intern(language);

				if (fenceChar == 0)
					return;

				if (detail.info.size > 0 && InBuffer(detail.info.text))
				{
					cursor = OffsetOf(detail.info.text);
					return;
				};

				if (const size_t found = text.find(std::string(fence_length, fenceChar), cursor); found != std::string_view::npos)
					cursor = (uint32_t)found;
			};

			void LeaveCode()
			{
				FinishLeaf();

				if (fenceChar == 0)
					return;

				const size_t closing = NextLineEnd(cursor);
				const size_t lineStart = text.rfind('\n', closing == 0 ? 0 : closing - 1);
				const size_t from = lineStart == std::string_view::npos ? 0 : lineStart;

				if (text.substr(from, closing - from).find(std::string(fence_length, fenceChar)) != std::string_view::npos)
					cursor = (uint32_t)closing;

				fenceChar = 0;
			};

			void FinishLeaf()
			{
				if (!leafOpen)
					return;

				leafOpen = false;
				sink = nullptr;

				if (leaf.kind == BlockKind::Code && codeLine.open)
					FlushCodeLine();

				if (leaf.kind == BlockKind::Paragraph || leaf.kind == BlockKind::Heading)
				{
					const auto isBreak = [](const Run& run) { return (run.marks & Mark::lineBreak) != 0; };

					while (!leaf.runs.empty() && isBreak(leaf.runs.back()))
						leaf.runs.pop_back();

					leaf.runs.erase(leaf.runs.begin(), std::ranges::find_if_not(leaf.runs, isBreak));
				};

				if (leaf.kind != BlockKind::Table
					&& leaf.kind != BlockKind::Code
					&& leaf.runs.empty())
				{
					continuing = false;
					return;
				};

				Emit(std::move(leaf));
			};

			void EmitRule()
			{
				FinishLeaf();
				Block block;
				block.kind = BlockKind::Rule;
				Emit(std::move(block));
			};

			void EmitFigure(const Figure& found)
			{
				const BlockKind kind = leaf.kind;
				const uint8_t level = leaf.level;
				const bool joins = split || !leaf.runs.empty();

				FinishLeaf();
				continuing = joins;

				Block block;
				block.kind = BlockKind::Figure;
				block.runs.push_back({ (uint32_t)found.begin, (uint32_t)found.end, Mark::none, 0, 0 });
				block.path = Intern(FigureFile(text.substr(found.pathBegin, found.pathEnd - found.pathBegin)));
				Emit(std::move(block));

				BeginLeaf(kind, level);
				split = true;
				continuing = true;
				cursor = (uint32_t)found.end;
			};

			void EnterAdmonition(std::string_view type)
			{
				FinishLeaf();
				Level level;
				level.id = ++levelIds;
				level.hasContainer = true;
				level.container.kind = ContainerKind::Quote;
				levels.push_back(level);

				Run run;
				run.marks = Mark::strong;
				run.shown = Intern(TitleCase(type));
				run.begin = run.end = cursor;

				for (size_t at = text.find(admonition_open, cursor); at != std::string_view::npos; at = text.find(admonition_open, at + 1))
				{
					const std::string_view tag = text.substr(at + admonition_open.size(), type.size());

					if (EqualNoCase(tag, type) && text.substr(at + admonition_open.size() + type.size(), 1) == "]")
					{
						run.begin = (uint32_t)at;
						run.end = (uint32_t)(at + admonition_open.size() + type.size() + 1);
						break;
					};
				};

				cursor = run.end;

				Block block;
				block.kind = BlockKind::Paragraph;
				block.runs.push_back(run);
				Emit(std::move(block));
			};

			void EnterList(bool ordered, unsigned start, bool tight)
			{
				FinishLeaf();
				Level level;
				level.id = ++levelIds;
				level.listLike = true;
				level.tight = tight;
				level.ordered = ordered;
				level.next = start;
				Place(level);
				levels.push_back(level);
			};

			void EnterItem(const MD_BLOCK_LI_DETAIL& detail)
			{
				FinishLeaf();
				Level& list = levels.back();
				Level level;
				level.id = ++levelIds;
				level.listLike = true;
				level.tight = list.tight;
				level.hasContainer = true;
				if (list.ordered)
					level.container.number = list.next++;

				if (detail.is_task)
				{
					level.container.kind = ContainerKind::Task;
					level.container.checked = detail.task_mark == 'x' || detail.task_mark == 'X';
				}
				else level.container.kind = list.ordered ? ContainerKind::Ordered : ContainerKind::Bullet;

				levels.push_back(level);
			};

			void EnterQuote()
			{
				FinishLeaf();
				Level level;
				level.id = ++levelIds;
				level.hasContainer = true;
				level.container.kind = ContainerKind::Quote;
				levels.push_back(level);
			};

			void EnterFootnotes()
			{
				FinishLeaf();
				Level level;
				level.id = ++levelIds;
				level.listLike = true;
				level.tight = true;
				level.footnotes = true;
				Place(level);
				levels.push_back(level);
			};

			void EnterFootnote(unsigned id)
			{
				FinishLeaf();
				Level level;
				level.id = ++levelIds;
				level.listLike = true;
				level.tight = true;
				level.hasContainer = true;
				level.container.kind = ContainerKind::Ordered;
				level.container.number = id;
				levels.push_back(level);
			};

			void Place(Level& level) const
			{
				level.depth = (size_t)std::ranges::count_if(levels, &Level::hasContainer);
				level.firstBlock = document.blocks.size();
			};

			// Tells the numbered items of a list the largest number in it.
			void NumberWidth(const Level& list)
			{
				uint32_t widest = list.next == 0 ? 0 : list.next - 1;

				for (size_t at = list.firstBlock; list.footnotes && at < document.blocks.size(); at++)
					if (document.blocks[at].containers.size() > list.depth)
						widest = std::max(widest, document.blocks[at].containers[list.depth].number);

				for (size_t at = list.firstBlock; at < document.blocks.size(); at++)
				{
					std::vector<Container>& containers = document.blocks[at].containers;

					if (containers.size() > list.depth && containers[list.depth].kind == ContainerKind::Ordered)
						containers[list.depth].widest = widest;
				};
			};

			void Leave()
			{
				FinishLeaf();

				if (levels.back().ordered || levels.back().footnotes)
					NumberWidth(levels.back());

				levels.pop_back();
			};

			void EnterTable()
			{
				BeginBlock(BlockKind::Table, 0, Mark::none);
				sink = nullptr;
			};

			void EnterCell(Align align)
			{
				if (inHead)
					leaf.columns.push_back(align);

				leaf.rows.back().emplace_back();
				sink = &leaf.rows.back().back().runs;
			};

			#pragma endregion

			#pragma region Text

			void Push(Run run)
			{
				if (!sink || figureOpen)
					return;

				if (!sink->empty())
				{
					Run& last = *sink->rbegin();

					if (run.begin < run.end
						&& last.end == run.begin
						&& last.marks == run.marks
						&& last.link == run.link
						&& last.shown == 0
						&& run.shown == 0
						&& (run.marks & Mark::lineBreak) == 0)
					{
						last.end = run.end;
						cursor = run.end;
						return;
					};
				};

				if ((run.marks & Mark::lineBreak) == 0)
					cursor = std::max(cursor, run.end);

				sink->push_back(run);
			};

			Run Here() const
			{
				Run run;
				run.begin = run.end = cursor;
				run.marks = marks;
				run.link = link;

				return run;
			};

			void CodeText(const char* at, unsigned size)
			{
				if (size == 1 && *at == '\n')
				{
					FlushCodeLine();
					return;
				};

				codeLine.open = true;

				if (!InBuffer(at))
				{
					codeLine.text.append(at, size);
					return;
				};

				const uint32_t begin = OffsetOf(at);
				codeLine.text.append(text.substr(begin, size));

				if (!codeLine.any)
					codeLine.begin = begin;

				codeLine.any = true;
				codeLine.end = begin + size;
				cursor = codeLine.end;
			};

			void AddText(MD_TEXTTYPE type, const char* at, unsigned size)
			{
				EnsureLeaf();

				if (leaf.kind == BlockKind::Code)
				{
					CodeText(at, size);
					return;
				};

				Run run = Here();

				if (type == MD_TEXT_BR || type == MD_TEXT_SOFTBR)
				{
					run.marks = Mark::lineBreak;
					run.link = 0;
					Push(run);
					return;
				};

				if (size == 0)
					return;

				if (InBuffer(at))
				{
					run.begin = OffsetOf(at);
					run.end = run.begin + size;
				};

				if (type == MD_TEXT_NULLCHAR)
					run.shown = Intern(replacement);
				else if (type == MD_TEXT_ENTITY)
				{
					const std::string decoded = DecodeEntity(std::string_view(at, size));

					if (!decoded.empty())
						run.shown = Intern(decoded);
				}
				else if (!InBuffer(at))
					run.shown = Intern(std::string_view(at, size));

				Push(run);
			};

			void EnterSpan(MD_SPANTYPE type, void* detail)
			{
				EnsureLeaf();
				spans.push_back({ marks, link });

				switch (type)
				{
				case MD_SPAN_STRONG:
					marks |= Mark::strong;
					break;
				case MD_SPAN_EM:
					marks |= Mark::emphasis;
					break;
				case MD_SPAN_DEL:
					marks |= Mark::strike;
					break;
				case MD_SPAN_CODE:
					marks |= Mark::code;
					break;
				case MD_SPAN_A:
				{
					const std::string href = Attribute(((MD_SPAN_A_DETAIL*)detail)->href);
					link = href.empty() ? 0 : Intern(href);
					break;
				}
				case MD_SPAN_IMG:
					EnterImage(((MD_SPAN_IMG_DETAIL*)detail)->src);
					break;
				case MD_SPAN_FOOTNOTE_REF:
					AddFootnoteReference(*(MD_SPAN_FOOTNOTE_REF_DETAIL*)detail);
					break;
				default:
					break;
				};
			};

			void LeaveSpan(MD_SPANTYPE type)
			{
				if (type == MD_SPAN_IMG && figure)
				{
					const Figure& found = *figure;
					figure = nullptr;
					figureOpen = false;
					EmitFigure(found);
				};

				marks = spans.back().marks;
				link = spans.back().link;
				spans.pop_back();
			};

			void EnterImage(const MD_ATTRIBUTE& source)
			{
				const Figure* found = nullptr;

				if (InBuffer(source.text))
				{
					const uint32_t at = OffsetOf(source.text);
					const auto match = std::ranges::find(figures, (size_t)at, &Figure::destination);

					if (match != figures.end() && match->destinationEnd - match->destination == source.size)
						found = &*match;
				};

				if (found && leaf.kind != BlockKind::Table && leaf.kind != BlockKind::Code)
				{
					figure = found;
					figureOpen = true;
					return;
				};

				const std::string destination = found
					? std::string(text.substr(found->pathBegin, found->pathEnd - found->pathBegin))
					: Attribute(source);
				link = destination.empty() ? 0 : Intern(destination);
			};

			void AddFootnoteReference(const MD_SPAN_FOOTNOTE_REF_DETAIL& detail)
			{
				Run run = Here();
				size_t begin = cursor;

				if (InBuffer(detail.label.text) && OffsetOf(detail.label.text) >= footnote_open.size())
					begin = OffsetOf(detail.label.text) - footnote_open.size();
				else if (const size_t found = text.find(footnote_open, cursor); found != std::string_view::npos)
					begin = found;

				const size_t close = text.find(']', begin);
				run.begin = (uint32_t)begin;
				run.end = (uint32_t)(close == std::string_view::npos ? begin : close + 1);
				run.shown = Intern("[" + std::to_string(detail.id) + "]");
				Push(run);
			};

			#pragma endregion
		};

		Builder& BuilderOf(void* user)
		{
			return *(Builder*)user;
		};

		int EnterBlock(MD_BLOCKTYPE type, void* detail, void* user)
		{
			Builder& builder = BuilderOf(user);

			switch (type)
			{
			case MD_BLOCK_QUOTE:
				builder.EnterQuote();
				break;
			case MD_BLOCK_ADMONITION:
			{
				const MD_ATTRIBUTE& tag = ((MD_BLOCK_ADMONITION_DETAIL*)detail)->type;
				builder.EnterAdmonition(std::string_view(tag.text, tag.size));
				break;
			}
			case MD_BLOCK_UL:
				builder.EnterList(false, 0, ((MD_BLOCK_UL_DETAIL*)detail)->is_tight != 0);
				break;
			case MD_BLOCK_OL:
				builder.EnterList(true, ((MD_BLOCK_OL_DETAIL*)detail)->start, ((MD_BLOCK_OL_DETAIL*)detail)->is_tight != 0);
				break;
			case MD_BLOCK_LI:
				builder.EnterItem(*(MD_BLOCK_LI_DETAIL*)detail);
				break;
			case MD_BLOCK_FOOTNOTE_DEF_SECTION:
				builder.EnterFootnotes();
				break;
			case MD_BLOCK_FOOTNOTE_DEF:
				builder.EnterFootnote(((MD_BLOCK_FOOTNOTE_DEF_DETAIL*)detail)->id);
				break;
			case MD_BLOCK_HR:
				builder.EmitRule();
				break;
			case MD_BLOCK_H:
				builder.BeginBlock(BlockKind::Heading, (uint8_t)((MD_BLOCK_H_DETAIL*)detail)->level, Mark::heading);
				break;
			case MD_BLOCK_CODE:
				builder.EnterCode(*(MD_BLOCK_CODE_DETAIL*)detail);
				break;
			case MD_BLOCK_P:
				builder.BeginBlock(BlockKind::Paragraph, 0, Mark::none);
				break;
			case MD_BLOCK_TABLE:
				builder.EnterTable();
				break;
			case MD_BLOCK_THEAD:
				builder.inHead = true;
				break;
			case MD_BLOCK_TR:
				builder.leaf.rows.emplace_back();
				break;
			case MD_BLOCK_TH:
			case MD_BLOCK_TD:
				builder.EnterCell((Align)((MD_BLOCK_TD_DETAIL*)detail)->align);
				break;
			default:
				break;
			};

			return 0;
		};

		int LeaveBlock(MD_BLOCKTYPE type, void*, void* user)
		{
			Builder& builder = BuilderOf(user);

			switch (type)
			{
			case MD_BLOCK_QUOTE:
			case MD_BLOCK_ADMONITION:
			case MD_BLOCK_UL:
			case MD_BLOCK_OL:
			case MD_BLOCK_LI:
			case MD_BLOCK_FOOTNOTE_DEF_SECTION:
			case MD_BLOCK_FOOTNOTE_DEF:
				builder.Leave();
				break;
			case MD_BLOCK_P:
			case MD_BLOCK_H:
			case MD_BLOCK_TABLE:
				builder.FinishLeaf();
				break;
			case MD_BLOCK_CODE:
				builder.LeaveCode();
				break;
			case MD_BLOCK_THEAD:
				builder.inHead = false;
				builder.leaf.headRows = (uint32_t)builder.leaf.rows.size();
				break;
			case MD_BLOCK_TH:
			case MD_BLOCK_TD:
				builder.sink = nullptr;
				break;
			default:
				break;
			};

			return 0;
		};

		int EnterSpan(MD_SPANTYPE type, void* detail, void* user)
		{
			BuilderOf(user).EnterSpan(type, detail);

			return 0;
		};

		int LeaveSpan(MD_SPANTYPE type, void*, void* user)
		{
			BuilderOf(user).LeaveSpan(type);

			return 0;
		};

		int TextOf(MD_TEXTTYPE type, const MD_CHAR* at, MD_SIZE size, void* user)
		{
			BuilderOf(user).AddText(type, at, size);

			return 0;
		};
	};

	Document Parse(std::string_view text)
	{
		Builder builder;
		builder.text = text;
		builder.figures = FindFigures(text);

		std::string copy(text);

		for (const Figure& figure : builder.figures)
			std::fill(copy.begin() + figure.destination, copy.begin() + figure.destinationEnd, mask_letter);

		builder.base = copy.data();

		MD_PARSER parser = { };
		parser.flags = parser_flags;
		parser.enter_block = EnterBlock;
		parser.leave_block = LeaveBlock;
		parser.enter_span = EnterSpan;
		parser.leave_span = LeaveSpan;
		parser.text = TextOf;

		md_parse(copy.data(), (MD_SIZE)copy.size(), &parser, &builder);
		builder.FinishLeaf();

		return std::move(builder.document);
	};

	Document Lines(std::string_view text, bool diff)
	{
		Document document;
		size_t begin = 0;

		while (begin <= text.size())
		{
			const size_t newline = text.find('\n', begin);
			size_t end = newline == std::string_view::npos ? text.size() : newline;
			const size_t next = end + 1;

			if (end > begin && text[end - 1] == '\r')
				end--;

			Block block;

			if (end > begin)
			{
				Run run;
				run.begin = (uint32_t)begin;
				run.end = (uint32_t)end;

				if (diff && text[begin] == '+')
					run.marks = Mark::added;
				else if (diff && text[begin] == '-')
					run.marks = Mark::removed;

				block.runs.push_back(run);
			};

			document.blocks.push_back(std::move(block));
			begin = next;
		};

		return document;
	};

	std::string_view StringOf(const Document& document, StringRef ref)
	{
		if (ref == 0 || ref > document.strings.size())
			return { };

		return document.strings[ref - 1];
	};

	std::string_view Shown(const Document& document, std::string_view text, const Run& run)
	{
		if (run.shown != 0)
			return StringOf(document, run.shown);

		if (run.begin >= run.end || run.end > text.size())
			return { };

		return text.substr(run.begin, run.end - run.begin);
	};

	std::string CodeOf(
		const Document& document,
		std::string_view text,
		const Block& block)
	{
		std::string code;

		for (const Run& run : block.runs)
		{
			if (&run != &block.runs.front())
				code += '\n';

			code += Shown(document, text, run);
		};

		return code;
	};

	bool IsWebUrl(std::string_view url)
	{
		const size_t scheme = WebSchemeLength(url);

		return scheme != 0
			&& url.size() > scheme
			&& std::ranges::none_of(url, [](char letter) { return (unsigned char)letter <= ' ' || (unsigned char)letter == delete_control; });
	};

	std::string FigureFile(std::string_view link)
	{
		if (!link.starts_with(file_scheme))
			return std::string(link);

		const std::string_view path = link.substr(file_scheme.size());
		std::string file;

		for (size_t at = 0; at < path.size(); at++)
		{
			unsigned char letter = 0;

			if (path[at] == '%'
				&& at + escape_length <= path.size()
				&& std::from_chars(path.data() + at + 1, path.data() + at + escape_length, letter, hex).ptr == path.data() + at + escape_length)
			{
				file += (char)letter;
				at += escape_length - 1;
			}
			else file += path[at];
		};

		return file;
	};

	std::vector<std::string> FigurePaths(std::string_view text)
	{
		std::vector<std::string> paths;

		if (text.find(figure_open) == std::string_view::npos)
			return paths;

		const Document document = Parse(text);

		for (const Block& block : document.blocks)
			if (block.kind == BlockKind::Figure)
				paths.emplace_back(StringOf(document, block.path));

		return paths;
	};
};
