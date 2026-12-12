#include "TextLayout.h"

#include <algorithm>
#include <cmath>
#include <numeric>
#include <string>
#include <string_view>
#include <vector>


namespace Loom::TextLayout
{
	namespace
	{
		constexpr unsigned char two_byte_lead = 0xC0;
		constexpr unsigned char three_byte_lead = 0xE0;
		constexpr unsigned char four_byte_lead = 0xF0;

		constexpr float blank_line = 0.5f;
		constexpr float heading_rule_height = 0.25f;
		constexpr float quote_bar_width = 3;
		constexpr float table_line_width = 1;
		constexpr float cell_padding_share = 0.5f;
		constexpr float ordered_gap_share = 0.25f;
		constexpr float centre_divisor = 2;
		constexpr float frame_padding = 8;
		constexpr float frame_bar_height = 8;
		constexpr float thumb_inset = 2;
		constexpr float thumb_min_width = 16;
		constexpr size_t max_rule_level = 2;
		constexpr std::string_view widest_letter = "M";
		constexpr std::string_view number_suffix = ".";

		using Markdown::Align;
		using Markdown::Block;
		using Markdown::BlockKind;
		using Markdown::Cell;
		using Markdown::Container;
		using Markdown::ContainerKind;
		using Markdown::Run;

		struct Context
		{
			std::string_view text;
			const Markdown::Document& document;
			float width;
			float lineHeight;
			float indentWidth;
			const Measure& measure;
			const FigureHeight& figureHeight;
			const Measure& codeMeasure;
			Layout& layout;
		};

		#pragma region Placing

		std::string_view ShownText(
			const Markdown::Document& document,
			std::string_view text,
			const Piece& piece)
		{
			return Markdown::Shown(document, text, Run{ piece.begin, piece.end, piece.marks, piece.link, piece.shown });
		};

		// Places text on lines, joining what follows on from the last piece.
		struct Placer
		{
			std::vector<Piece>& pieces;
			float width;
			float lineHeight;
			float left = 0;
			float x = 0;
			float y = 0;
			size_t firstOfParagraph = 0;
			uint32_t frame = 0;

			void NewLine()
			{
				x = left;
				y += lineHeight;
			};

			void Place(
				size_t begin,
				size_t end,
				float advance,
				const Run& run,
				CodeSyntax::Token token = CodeSyntax::Token::Plain)
			{
				const bool joins = pieces.size() > firstOfParagraph
					&& run.shown == 0
					&& pieces.back().shown == 0
					&& pieces.back().marks == run.marks
					&& pieces.back().link == run.link
					&& pieces.back().token == token
					&& pieces.back().y == y
					&& pieces.back().end == begin;

				if (joins)
					pieces.back().end = (uint32_t)end;
				else pieces.push_back({ (uint32_t)begin, (uint32_t)end, x, y, run.marks, run.link, run.shown, frame, token });

				x += advance;
			};
		};

		// How many bytes of token fit in space, ending on a code point.
		size_t Fit(
			std::string_view token,
			float space,
			const Measure& measure,
			float& fitted)
		{
			size_t at = 0;
			fitted = 0;

			while (at < token.size())
			{
				const size_t length = std::min(CodePointLength(token[at]), token.size() - at);
				const float advance = measure(token.substr(at, length));

				if (fitted + advance > space)
					break;

				fitted += advance;
				at += length;
			};

			return at;
		};

		void PlaceWord(
			Placer& placer,
			std::string_view text,
			size_t begin,
			size_t end,
			const Run& run,
			const Measure& measure)
		{
			const bool spaced = text[end - 1] == ' ';
			const size_t wordEnd = spaced ? end - 1 : end;
			const float word = measure(text.substr(begin, wordEnd - begin));
			const float space = spaced ? measure(" ") : 0;

			if (placer.x > placer.left && placer.x + word > placer.width)
				placer.NewLine();

			if (word <= placer.width - placer.left)
			{
				placer.Place(begin, end, word + space, run);
				return;
			};

			size_t at = begin;

			while (at < wordEnd)
			{
				float fitted = 0;
				size_t fit = Fit(text.substr(at, wordEnd - at), placer.width - placer.x, measure, fitted);

				if (fit == 0)
				{
					fit = CodePointLength(text[at]);
					fitted = measure(text.substr(at, fit));
				};

				placer.Place(at, at + fit, fitted, run);
				at += fit;

				if (at < wordEnd)
					placer.NewLine();
			};
		};

		void PlaceRuns(
			Placer& placer,
			const Context& context,
			const std::vector<Run>& runs)
		{
			for (const Run& run : runs)
			{
				if (run.marks & Markdown::Mark::lineBreak)
				{
					placer.NewLine();
					continue;
				};

				if (run.shown != 0)
				{
					const float advance = context.measure(Markdown::StringOf(context.document, run.shown));

					if (placer.x > placer.left && placer.x + advance > placer.width)
						placer.NewLine();

					placer.Place(run.begin, run.end, advance, run);
					continue;
				};

				const std::string_view runText = context.text.substr(0, run.end);
				size_t at = run.begin;

				while (at < run.end)
				{
					const size_t space = runText.find(' ', at);
					const size_t end = space == std::string_view::npos ? run.end : space + 1;

					PlaceWord(placer, context.text, at, end, run, context.measure);
					at = end;
				};
			};
		};

		// Code keeps every space and never wraps: a line wider than its frame scrolls. Returns the line's width.
		float PlaceCodeLine(
			Placer& placer,
			const Context& context,
			const Run& run,
			CodeSyntax::Language language,
			CodeSyntax::State& state)
		{
			if (run.shown != 0)
				placer.Place(run.begin, run.end, context.codeMeasure(Markdown::StringOf(context.document, run.shown)), run);
			else
			{
				const std::string_view line = context.text.substr(run.begin, run.end - run.begin);

				for (const CodeSyntax::Span& span : CodeSyntax::Tokenise(language, line, state))
				{
					const float advance = context.codeMeasure(line.substr(span.begin, span.end - span.begin));

					placer.Place(run.begin + span.begin, run.begin + span.end, advance, run, span.token);
				};
			};

			const float width = placer.x - placer.left;

			placer.NewLine();

			return width;
		};

		#pragma endregion

		#pragma region Blocks

		struct Columns
		{
			std::vector<float> lefts;
			float content = 0;
		};

		bool IsList(const Container& container)
		{
			return container.kind != ContainerKind::Quote;
		};

		float ColumnWidth(
			const Context& context,
			const Container& container)
		{
			if (container.kind != ContainerKind::Ordered)
				return context.indentWidth;

			const float label = context.measure(std::to_string(std::max(container.number, container.widest)) + std::string(number_suffix));

			return std::max(context.indentWidth, label + context.indentWidth * ordered_gap_share);
		};

		Columns ColumnsOf(
			const Context& context,
			const Block& block)
		{
			Columns columns;

			for (const Container& container : block.containers)
			{
				columns.lefts.push_back(columns.content);
				columns.content += ColumnWidth(context, container);
			};

			return columns;
		};

		void AddMarkers(
			const Context& context,
			const Block& block,
			const Columns& columns,
			float top)
		{
			uint8_t depth = 0;

			for (size_t index = 0; index < block.containers.size(); index++)
			{
				const Container& container = block.containers[index];

				if (!IsList(container))
					continue;

				if (container.marker)
				{
					Ornament marker;
					marker.x = columns.lefts[index];
					marker.y = top;
					marker.width = ColumnWidth(context, container);
					marker.height = context.lineHeight;

					if (container.kind == ContainerKind::Ordered)
					{
						marker.kind = OrnamentKind::Number;
						marker.text = container.number;
					}
					else if (container.kind == ContainerKind::Task)
						marker.kind = container.checked ? OrnamentKind::TickedBox : OrnamentKind::Box;
					else
					{
						marker.kind = OrnamentKind::Bullet;
						marker.depth = depth;
					};

					context.layout.ornaments.push_back(marker);
				};

				depth++;
			};
		};

		// Whether the block before sits in the same containers down to this depth.
		bool SharesContainers(
			const Block* previous,
			const Block& block,
			size_t depth)
		{
			if (previous == nullptr || previous->containers.size() <= depth)
				return false;

			for (size_t index = 0; index <= depth; index++)
				if (block.containers[index].marker
					|| previous->containers[index].kind != block.containers[index].kind)
					return false;

			return true;
		};

		void AddBars(
			const Context& context,
			const Block& block,
			const Block* previous,
			const Columns& columns,
			float gapTop,
			float top,
			float bottom)
		{
			for (size_t index = 0; index < block.containers.size(); index++)
			{
				if (block.containers[index].kind != ContainerKind::Quote)
					continue;

				Ornament bar;
				bar.kind = OrnamentKind::QuoteBar;
				bar.x = columns.lefts[index];
				bar.y = SharesContainers(previous, block, index) ? gapTop : top;
				bar.width = quote_bar_width;
				bar.height = bottom - bar.y;

				context.layout.ornaments.push_back(bar);
			};
		};

		float LayOutText(
			const Context& context,
			const Block& block,
			float left,
			float top)
		{
			Placer placer{ context.layout.pieces, context.width, context.lineHeight };
			placer.left = left;
			placer.x = left;
			placer.y = top;
			placer.firstOfParagraph = context.layout.pieces.size();

			if (block.runs.empty() && block.kind == BlockKind::Paragraph)
				return top + context.lineHeight * blank_line;

			PlaceRuns(placer, context, block.runs);

			float bottom = placer.y + context.lineHeight;

			if (block.kind == BlockKind::Heading && block.level <= max_rule_level)
			{
				Ornament rule;
				rule.kind = OrnamentKind::Rule;
				rule.x = left;
				rule.y = bottom;
				rule.width = context.width - left;
				rule.height = context.lineHeight * heading_rule_height;

				context.layout.ornaments.push_back(rule);
				bottom += rule.height;
			};

			return bottom;
		};

		float LayOutCode(
			const Context& context,
			const Block& block,
			size_t index,
			float left,
			float top)
		{
			const float width = context.width - left;
			const float head = context.lineHeight;
			const size_t lines = std::max<size_t>(block.runs.size(), 1);

			CodeFrame frame;
			frame.block = (uint32_t)index;
			frame.language = block.language;
			frame.header = { left, top, width, head };
			frame.copy = { left + width - head, top, head, head };
			frame.body = { left + frame_padding, top + head, std::max(0.0f, width - frame_padding * 2), context.lineHeight * lines };

			Placer placer{ context.layout.pieces, context.width, context.lineHeight };
			placer.left = frame.body.x;
			placer.x = frame.body.x;
			placer.y = frame.body.y;
			placer.firstOfParagraph = context.layout.pieces.size();
			placer.frame = (uint32_t)context.layout.frames.size() + 1;

			const CodeSyntax::Language language = CodeSyntax::LanguageOf(Markdown::StringOf(context.document, block.language));
			CodeSyntax::State state;

			for (const Run& run : block.runs)
				frame.content = std::max(frame.content, PlaceCodeLine(placer, context, run, language, state));

			const float bodyEnd = frame.body.y + frame.body.height;

			if (frame.MaxScroll() > 0)
				frame.bar = { frame.body.x, bodyEnd, frame.body.width, frame_bar_height };

			frame.outer = { left, top, width, bodyEnd + std::max(frame.bar.height, frame_padding) - top };
			context.layout.frames.push_back(frame);

			return top + frame.outer.height;
		};

		float CellWidth(
			const Context& context,
			const Cell& cell)
		{
			float widest = 0;
			float line = 0;

			for (const Run& run : cell.runs)
			{
				if (run.marks & Markdown::Mark::lineBreak)
				{
					widest = std::max(widest, line);
					line = 0;
					continue;
				};

				line += context.measure(Markdown::Shown(context.document, context.text, run));
			};

			return std::max(widest, line);
		};

		std::vector<float> ColumnWidths(
			const Context& context,
			const Block& block,
			float available,
			float padding)
		{
			std::vector<float> widths(block.columns.size(), 2 * padding);

			for (const std::vector<Cell>& row : block.rows)
				for (size_t column = 0; column < widths.size() && column < row.size(); column++)
					widths[column] = std::max(widths[column], CellWidth(context, row[column]) + 2 * padding);

			const float total = std::accumulate(widths.begin(), widths.end(), 0.0f);

			if (total <= available)
				return widths;

			const float share = available / widths.size();
			const float smallest = context.measure(widest_letter) + 2 * padding;
			float flexible = 0;
			float fixed = 0;

			for (const float width : widths)
				(width > share ? flexible : fixed) += width;

			const float scale = std::max(0.0f, available - fixed) / flexible;

			for (float& width : widths)
				if (width > share)
					width = std::max(smallest, width * scale);

			return widths;
		};

		void AlignCell(
			const Context& context,
			size_t first,
			float inner,
			Align align)
		{
			if (align != Align::Centre && align != Align::Right)
				return;

			std::vector<Piece>& pieces = context.layout.pieces;
			size_t at = first;

			while (at < pieces.size())
			{
				size_t end = at;

				while (end < pieces.size() && pieces[end].y == pieces[at].y)
					end++;

				std::string_view last = ShownText(context.document, context.text, pieces[end - 1]);

				if (last.ends_with(' '))
					last.remove_suffix(1);

				const float lineWidth = pieces[end - 1].x + context.measure(last) - pieces[at].x;
				const float gap = std::max(0.0f, inner - lineWidth);
				const float shift = align == Align::Right ? gap : gap / centre_divisor;

				for (size_t piece = at; piece < end; piece++)
					pieces[piece].x += shift;

				at = end;
			};
		};

		float LayOutTable(
			const Context& context,
			const Block& block,
			float left,
			float top)
		{
			if (block.rows.empty() || block.columns.empty())
				return top;

			const float padding = context.indentWidth * cell_padding_share;
			const std::vector<float> widths = ColumnWidths(context, block, context.width - left, padding);
			const float total = std::accumulate(widths.begin(), widths.end(), 0.0f);

			std::vector<Piece>& pieces = context.layout.pieces;
			std::vector<float> rowTops;
			float y = top;

			for (const std::vector<Cell>& row : block.rows)
			{
				rowTops.push_back(y);

				const size_t rowFirst = pieces.size();
				float bottom = y + context.lineHeight;
				float columnLeft = left;

				for (size_t column = 0; column < widths.size(); column++)
				{
					if (column < row.size())
					{
						Placer placer{ pieces, columnLeft + widths[column] - padding, context.lineHeight };
						placer.left = columnLeft + padding;
						placer.x = placer.left;
						placer.y = y;
						placer.firstOfParagraph = pieces.size();

						PlaceRuns(placer, context, row[column].runs);
						AlignCell(context, placer.firstOfParagraph, widths[column] - 2 * padding, block.columns[column]);

						bottom = std::max(bottom, placer.y + context.lineHeight);
					};

					columnLeft += widths[column];
				};

				std::stable_sort(
					pieces.begin() + rowFirst,
					pieces.end(),
					[](const Piece& a, const Piece& b)
				{
					return a.y != b.y ? a.y < b.y : a.x < b.x;
				});

				y = bottom;
			};

			rowTops.push_back(y);

			const size_t headRows = std::min<size_t>(block.headRows, block.rows.size());

			if (headRows > 0)
			{
				Ornament head;
				head.kind = OrnamentKind::TableHead;
				head.x = left;
				head.y = top;
				head.width = total;
				head.height = rowTops[headRows] - top;

				context.layout.ornaments.push_back(head);
			};

			for (size_t index = 0; index < rowTops.size(); index++)
			{
				Ornament line;
				line.kind = OrnamentKind::TableLine;
				line.x = left;
				line.y = index + 1 == rowTops.size() ? y - table_line_width : rowTops[index];
				line.width = total;
				line.height = table_line_width;

				context.layout.ornaments.push_back(line);
			};

			float columnLeft = left;

			for (size_t index = 0; index <= widths.size(); index++)
			{
				Ornament line;
				line.kind = OrnamentKind::TableLine;
				line.x = index == widths.size() ? columnLeft - table_line_width : columnLeft;
				line.y = top;
				line.width = table_line_width;
				line.height = y - top;

				context.layout.ornaments.push_back(line);

				if (index < widths.size())
					columnLeft += widths[index];
			};

			return y;
		};

		float LayOutBlock(
			const Context& context,
			const Block& block,
			size_t index,
			float left,
			float top)
		{
			switch (block.kind)
			{
				case BlockKind::Code:
					return LayOutCode(context, block, index, left, top);

				case BlockKind::Table:
					return LayOutTable(context, block, left, top);

				case BlockKind::Rule:
				{
					Ornament rule;
					rule.kind = OrnamentKind::Rule;
					rule.x = left;
					rule.y = top;
					rule.width = context.width - left;
					rule.height = context.lineHeight;

					context.layout.ornaments.push_back(rule);

					return top + rule.height;
				};

				case BlockKind::Figure:
				{
					Ornament figure;
					figure.kind = OrnamentKind::Figure;
					figure.x = left;
					figure.y = top;
					figure.width = context.width - left;
					figure.text = block.path;
					figure.height = context.figureHeight
						? context.figureHeight(Markdown::StringOf(context.document, block.path), figure.width)
						: context.lineHeight;

					context.layout.ornaments.push_back(figure);

					return top + figure.height;
				};

				default:
					return LayOutText(context, block, left, top);
			};
		};

		#pragma endregion

		#pragma region Hit testing

		// Where pieces sit once their frames are scrolled, and how wide they are in their own font.
		struct Placed
		{
			const Layout& layout;
			const Markdown::Document& document;
			std::string_view text;
			const Measure& measure;
			const Measure& codeMeasure;
			Scrolls scrolls;

			const Measure& MeasureOf(const Piece& piece) const
			{
				return piece.frame != 0 && codeMeasure ? codeMeasure : measure;
			};

			float X(const Piece& piece) const
			{
				return piece.x - ScrollOf(scrolls, piece.frame);
			};

			float Width(const Piece& piece) const
			{
				return MeasureOf(piece)(ShownText(document, text, piece));
			};

			// Whether x is where a piece shows: anywhere for text, inside its frame's body for code.
			bool Shows(
				const Piece& piece,
				float x) const
			{
				if (piece.frame == 0)
					return true;

				const Box& body = layout.frames[piece.frame - 1].body;

				return x >= body.x && x < body.x + body.width;
			};
		};

		const Piece* PieceAt(
			const Placed& placed,
			float x,
			float y,
			float lineHeight)
		{
			const auto found = std::ranges::find_if(placed.layout.pieces, [&placed, x, y, lineHeight](const Piece& piece)
			{
				const float left = placed.X(piece);

				return y >= piece.y
					&& y < piece.y + lineHeight
					&& x >= left
					&& x < left + placed.Width(piece)
					&& placed.Shows(piece, x);
			});

			return found == placed.layout.pieces.end() ? nullptr : &*found;
		};

		#pragma endregion

		#pragma region Input

		struct InputRow
		{
			size_t begin = 0;
			size_t end = 0;
			bool wrapped = false;
		};

		template <typename Each>
		void EachRow(std::string_view text, const Wrap& wrap, const Each& each)
		{
			size_t begin = 0;

			for (;;)
			{
				const size_t newline = text.find('\n', begin);
				const size_t end = newline == std::string_view::npos ? text.size() : newline;

				if (begin == end)
					each(InputRow{ begin, end, false });

				while (begin < end)
				{
					const size_t taken = std::clamp<size_t>(wrap(text.substr(begin, end - begin)), 1, end - begin);

					each(InputRow{ begin, begin + taken, begin + taken < end });
					begin += taken;
				};

				if (newline == std::string_view::npos)
					return;

				begin = newline + 1;
			};
		};

		#pragma endregion
	};

	#pragma region Input

	size_t CodePointLength(char lead)
	{
		const unsigned char byte = (unsigned char)lead;

		if (byte < two_byte_lead)
			return 1;

		if (byte < three_byte_lead)
			return 2;

		return byte < four_byte_lead ? 3 : 4;
	};

	int InputLines(std::string_view text, const Wrap& wrap)
	{
		int rows = 0;

		EachRow(text, wrap, [&rows](const InputRow&) { ++rows; });

		return rows;
	};

	InputCaret MoveRow(
		std::string_view text,
		InputCaret caret,
		RowStep step,
		const Wrap& wrap,
		const Measure& measure,
		float goal)
	{
		std::vector<InputRow> rows;

		EachRow(text, wrap, [&rows](const InputRow& row) { rows.push_back(row); });

		const size_t index = std::min(caret.index, text.size());
		size_t at = rows.size() - 1;

		while (rows[at].begin > index)
			--at;

		if (caret.trailing
			&& at > 0
			&& rows[at].begin == index
			&& rows[at - 1].wrapped)
			--at;

		if (step == RowStep::Up && at == 0)
			return { };

		if (step == RowStep::Down && at == rows.size() - 1)
			return { text.size(), false };

		const float aim = goal < 0 ? measure(text.substr(rows[at].begin, index - rows[at].begin)) : goal;
		const InputRow& row = rows[step == RowStep::Up ? at - 1 : at + 1];

		size_t nearest = row.begin;
		float x = 0;
		float gap = aim;

		for (size_t next = row.begin; next < row.end && x < aim;)
		{
			const size_t length = std::min(CodePointLength(text[next]), row.end - next);

			x += measure(text.substr(next, length));
			next += length;

			if (const float away = std::abs(x - aim); away < gap)
			{
				nearest = next;
				gap = away;
			};
		};

		return { nearest, row.wrapped && nearest == row.end };
	};

	#pragma endregion

	#pragma region Frames

	Box CodeFrame::Thumb(float scroll) const
	{
		const float maxScroll = MaxScroll();
		const float track = std::max(0.0f, bar.width - thumb_inset * 2);
		const float width = std::min(track, std::max(thumb_min_width, track * body.width / std::max(content, body.width)));
		const float share = maxScroll > 0 ? std::clamp(scroll, 0.0f, maxScroll) / maxScroll : 0;

		return { bar.x + thumb_inset + (track - width) * share, bar.y + thumb_inset, width, std::max(0.0f, bar.height - thumb_inset * 2) };
	};

	float CodeFrame::ScrollAt(float thumbX) const
	{
		const float track = std::max(0.0f, bar.width - thumb_inset * 2);
		const float room = track - Thumb(0).width;

		return room > 0 ? std::clamp((thumbX - bar.x - thumb_inset) / room, 0.0f, 1.0f) * MaxScroll() : 0;
	};

	float ScrollOf(
		Scrolls scrolls,
		uint32_t frame)
	{
		return frame != 0 && frame <= scrolls.size() ? scrolls[frame - 1] : 0;
	};

	#pragma endregion

	#pragma region Layout

	Layout LayOut(
		std::string_view text,
		const Markdown::Document& document,
		float width,
		float lineHeight,
		float indentWidth,
		const Measure& measure,
		const FigureHeight& figureHeight,
		const Measure& codeMeasure)
	{
		Layout layout;
		Extend(layout, text, document, 0, width, lineHeight, indentWidth, measure, figureHeight, codeMeasure);

		return layout;
	};

	void Extend(
		Layout& layout,
		std::string_view text,
		const Markdown::Document& document,
		size_t from,
		float width,
		float lineHeight,
		float indentWidth,
		const Measure& measure,
		const FigureHeight& figureHeight,
		const Measure& codeMeasure)
	{
		float y = layout.height;

		if (from < layout.starts.size())
		{
			layout.pieces.resize(layout.starts[from].piece);
			layout.ornaments.resize(layout.starts[from].ornament);
			layout.frames.resize(layout.starts[from].frame);
			y = layout.starts[from].y;
			layout.starts.resize(from);
		};

		const Context context{ text, document, width, lineHeight, indentWidth, measure, figureHeight, codeMeasure ? codeMeasure : measure, layout };

		for (size_t index = layout.starts.size(); index < document.blocks.size(); index++)
		{
			const Block& block = document.blocks[index];
			const Block* const previous = index > 0 ? &document.blocks[index - 1] : nullptr;
			const size_t firstOrnament = layout.ornaments.size();
			const float gapTop = y;

			layout.starts.push_back({ (uint32_t)layout.pieces.size(), (uint32_t)firstOrnament, (uint32_t)layout.frames.size(), y });

			if (block.spaced)
				y += lineHeight * blank_line;

			const float top = y;
			const Columns columns = ColumnsOf(context, block);

			AddMarkers(context, block, columns, top);
			y = LayOutBlock(context, block, index, columns.content, top);
			AddBars(context, block, previous, columns, gapTop, top, y);

			std::stable_sort(
				layout.ornaments.begin() + firstOrnament,
				layout.ornaments.end(),
				[](const Ornament& a, const Ornament& b)
			{
				return a.y < b.y;
			});
		};

		layout.height = y;
	};

	#pragma endregion

	#pragma region Hit testing

	size_t OffsetAt(
		const Layout& layout,
		const Markdown::Document& document,
		std::string_view text,
		float x,
		float y,
		float lineHeight,
		const Measure& measure,
		const Measure& codeMeasure,
		Scrolls scrolls)
	{
		if (layout.pieces.empty())
			return 0;

		const auto header = std::ranges::find_if(layout.frames, [y](const CodeFrame& frame) { return y >= frame.header.y && y < frame.body.y; });

		if (header != layout.frames.end())
		{
			const uint32_t number = (uint32_t)(header - layout.frames.begin()) + 1;
			const auto first = std::ranges::find(layout.pieces, number, &Piece::frame);

			if (first != layout.pieces.end())
				return first->begin;
		};

		const Placed placed{ layout, document, text, measure, codeMeasure, scrolls };
		const auto apart = [](float point, float from, float to) { return point < from ? from - point : std::max(0.0f, point - to); };
		const auto lineApart = [y, lineHeight, &apart](const Piece& piece) { return apart(y, piece.y, piece.y + lineHeight); };
		const Piece& onLine = std::ranges::min(layout.pieces, { }, lineApart);
		const float lineY = onLine.y;

		if (onLine.frame != 0)
		{
			const Box& body = layout.frames[onLine.frame - 1].body;

			x = std::clamp(x, body.x, body.x + body.width);
		};

		const Piece* nearest = nullptr;
		float nearestApart = 0;

		for (const Piece& piece : layout.pieces)
		{
			if (piece.y != lineY)
				continue;

			const float left = placed.X(piece);
			const float distance = apart(x, left, left + placed.Width(piece));

			if (nearest == nullptr || distance <= nearestApart)
			{
				nearest = &piece;
				nearestApart = distance;
			};
		};

		const float left = placed.X(*nearest);

		if (x <= left)
			return nearest->begin;

		if (nearest->shown != 0)
			return x < left + placed.Width(*nearest) / centre_divisor ? nearest->begin : nearest->end;

		const Measure& pieceMeasure = placed.MeasureOf(*nearest);
		float at = left;
		size_t offset = nearest->begin;

		while (offset < nearest->end)
		{
			const size_t length = CodePointLength(text[offset]);
			const float advance = pieceMeasure(text.substr(offset, length));

			if (at + advance / centre_divisor > x)
				break;

			at += advance;
			offset += length;
		};

		return std::min<size_t>(offset, nearest->end);
	};

	bool OnText(
		const Layout& layout,
		const Markdown::Document& document,
		std::string_view text,
		float x,
		float y,
		float lineHeight,
		const Measure& measure,
		const Measure& codeMeasure,
		Scrolls scrolls)
	{
		return PieceAt({ layout, document, text, measure, codeMeasure, scrolls }, x, y, lineHeight) != nullptr;
	};

	const Piece* LinkAt(
		const Layout& layout,
		const Markdown::Document& document,
		std::string_view text,
		float x,
		float y,
		float lineHeight,
		const Measure& measure,
		const Measure& codeMeasure,
		Scrolls scrolls)
	{
		const Piece* const piece = PieceAt({ layout, document, text, measure, codeMeasure, scrolls }, x, y, lineHeight);

		return piece != nullptr && piece->link != 0 ? piece : nullptr;
	};

	#pragma endregion
};
