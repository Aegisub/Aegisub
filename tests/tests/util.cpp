// Copyright (c) 2013, Thomas Goyne <plorkyeran@aegisub.org>
//
// Permission to use, copy, modify, and distribute this software for any
// purpose with or without fee is hereby granted, provided that the above
// copyright notice and this permission notice appear in all copies.
//
// THE SOFTWARE IS PROVIDED "AS IS" AND THE AUTHOR DISCLAIMS ALL WARRANTIES
// WITH REGARD TO THIS SOFTWARE INCLUDING ALL IMPLIED WARRANTIES OF
// MERCHANTABILITY AND FITNESS. IN NO EVENT SHALL THE AUTHOR BE LIABLE FOR
// ANY SPECIAL, DIRECT, INDIRECT, OR CONSEQUENTIAL DAMAGES OR ANY DAMAGES
// WHATSOEVER RESULTING FROM LOSS OF USE, DATA OR PROFITS, WHETHER IN AN
// ACTION OF CONTRACT, NEGLIGENCE OR OTHER TORTIOUS ACTION, ARISING OUT OF
// OR IN CONNECTION WITH THE USE OR PERFORMANCE OF THIS SOFTWARE.
//
// Aegisub Project http://www.aegisub.org/

#include <libaegisub/util.h>

#include <main.h>

#include <cmath>
#include <cstdlib>
#include <limits>
#include <locale>
#include <typeinfo>

class lagi_util : public libagi { };

namespace agi {
TEST(lagi_util, get_env) {
	EXPECT_FALSE(util::GetEnv("AEGISUB_TEST_UNSET_VARIABLE").has_value());

	// Non-ASCII, to check that the value is converted to UTF-8 on Windows
#ifdef _WIN32
	_wputenv_s(L"AEGISUB_TEST_GET_ENV", L"\u00e9\u65e5");
#else
	setenv("AEGISUB_TEST_GET_ENV", "\xc3\xa9\xe6\x97\xa5", 1);
#endif
	auto value = util::GetEnv("AEGISUB_TEST_GET_ENV");
	ASSERT_TRUE(value.has_value());
	EXPECT_EQ("\xc3\xa9\xe6\x97\xa5", *value);
}

TEST(lagi_util, try_parse_double) {
	double d = 0.0;
	EXPECT_TRUE(util::try_parse("1.0", &d));
	EXPECT_EQ(1.0, d);

	EXPECT_FALSE(util::try_parse("aaa", &d));
	EXPECT_EQ(1.0, d);

	EXPECT_FALSE(util::try_parse("2aaa", &d));
	EXPECT_EQ(1.0, d);
}

TEST(lagi_util, try_parse_int) {
	int i = 0;
	EXPECT_TRUE(util::try_parse("1", &i));
	EXPECT_EQ(1, i);

	EXPECT_FALSE(util::try_parse("2.0", &i));
	EXPECT_EQ(1.0, i);
}

TEST(lagi_util, try_parse_boundaries) {
	int i = 42;
	EXPECT_TRUE(util::try_parse("-2147483648", &i));
	EXPECT_EQ(std::numeric_limits<int>::min(), i);
	for (auto input : {"", "2147483648", "-2147483649", " 1", "1 ", "1x"}) {
		SCOPED_TRACE(input);
		EXPECT_FALSE(util::try_parse(input, &i));
		EXPECT_EQ(std::numeric_limits<int>::min(), i);
	}

	double d = 42;
	EXPECT_TRUE(util::try_parse("-1.25e+2", &d));
	EXPECT_EQ(-125, d);
	for (auto input : {"", " 1", "1 ", "1x", "1e"}) {
		SCOPED_TRACE(input);
		EXPECT_FALSE(util::try_parse(input, &d));
		EXPECT_EQ(-125, d);
	}
	EXPECT_FALSE(util::try_parse("1e309", &d));
	EXPECT_EQ(-125, d);
	EXPECT_TRUE(util::try_parse("-inf", &d));
	EXPECT_TRUE(std::isinf(d));
	EXPECT_LT(d, 0);
	EXPECT_TRUE(util::try_parse("nan", &d));
	EXPECT_TRUE(std::isnan(d));

	std::string_view slice("123extra", 3);
	EXPECT_TRUE(util::try_parse(slice, &i));
	EXPECT_EQ(123, i);
}

TEST(lagi_util, init_locale_uses_std_numeric_facets) {
	// Boost.Locale's numeric facets crash on older macOS when built with a
	// newer SDK (#733), so InitLocale must not install them.

	// These need to be written into variables first to shut up a compiler warning.
	decltype(auto) get_facet = std::use_facet<std::num_get<char>>(std::locale());
	decltype(auto) put_facet = std::use_facet<std::num_put<char>>(std::locale());

	EXPECT_EQ(typeid(std::num_get<char>), typeid(get_facet));
	EXPECT_EQ(typeid(std::num_put<char>), typeid(put_facet));
}

}
