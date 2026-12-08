#include "doctest.h"

#include "TextLayout.h"

#include <algorithm>
#include <string_view>

using namespace Loom::TextLayout;

#pragma region Helpers

namespace
{
	constexpr float letter = 10;
	constexpr size_t row_bytes = 5;

	float Width(std::string_view text)
	{
		float width = 0;

		for (size_t at = 0; at < text.size(); at += CodePointLength(text[at]))
			width += letter;

		return width;
	};

	size_t Rows(std::string_view text)
	{
		return std::min(row_bytes, text.size());
	};
};

#pragma endregion

TEST_SUITE("Loom TextLayout")
{
	TEST_CASE("a code point's length is read from its lead byte")
	{
		CHECK(CodePointLength('a') == 1);
		CHECK(CodePointLength((char)0xC3) == 2);
		CHECK(CodePointLength((char)0xE2) == 3);
		CHECK(CodePointLength((char)0xF0) == 4);
		CHECK(CodePointLength((char)0x80) == 1);
	};

	TEST_CASE("up and down in empty text stay at its start")
	{
		const InputCaret start{ };

		CHECK(MoveRow("", start, RowStep::Up, Rows, Width) == start);
		CHECK(MoveRow("", start, RowStep::Down, Rows, Width) == start);
	};
};
