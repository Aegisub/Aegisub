// Copyright (c) 2012, Thomas Goyne <plorkyeran@aegisub.org>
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

#include "parser.h"

#define BOOST_SPIRIT_NO_STANDARD_WIDE
#include <boost/fusion/include/adapt_struct.hpp>
#include <boost/spirit/home/x3.hpp>

// dialogue_parser.h needs to be included last because of windows.h memes
#include "libaegisub/color.h"
#include "libaegisub/exception.h"
#include "libaegisub/ass/dialogue_parser.h"

BOOST_FUSION_ADAPT_STRUCT(agi::Color, r, g, b, a)

namespace {
namespace x3 = boost::spirit::x3;

constexpr auto unpack_color = [](auto& ctx) {
	auto abgr = static_cast<unsigned int>(x3::_attr(ctx));
	x3::_val(ctx) = agi::Color(abgr & 0xFF, (abgr >> 8) & 0xFF, (abgr >> 16) & 0xFF, (abgr >> 24) & 0xFF);
};

// #abc -> #aabbcc
constexpr auto expand_hex = [](auto& ctx) {
	x3::_val(ctx) = x3::_attr(ctx) * 17;
};

template <int N>
using hex_parser = x3::uint_parser<unsigned int, 16, N, N>;

const auto hex_char = x3::rule<class hex_char, unsigned char>{} = hex_parser<1>{}[expand_hex];
const auto hex_byte = hex_parser<2>{};
const auto rgb_component = x3::uint_parser<unsigned char, 10, 1, 3>{};
const auto blank = x3::omit[*x3::blank];
const auto comma = blank >> ',' >> blank;
const auto no_alpha = x3::attr(static_cast<unsigned char>(0));

const auto css_color = x3::rule<class css_color, agi::Color>{}
	= (x3::lit("rgb(") >> blank >> rgb_component >> comma >> rgb_component >> comma >> rgb_component >> blank >> ')' >> no_alpha)
	| (x3::lit("rgba(") >> blank >> rgb_component >> comma >> rgb_component >> comma >> rgb_component >> comma >> rgb_component >> blank >> ')')
	| ('#' >> hex_byte >> hex_byte >> hex_byte >> no_alpha)
	| ('#' >> hex_char >> hex_char >> hex_char >> no_alpha);


// Order is important here; SSA's plain decimal numbers need to come before the
// ASS option as decimal numbers of the appropriate length are also valid hex
// numbers. ASS with alpha needs to come before ASS without alpha for the same
// reason.
const auto ass_color = x3::rule<class ass_color, agi::Color>{}
	= (x3::int_[unpack_color]
	| (-x3::lit('&') >> -(x3::lit('H') | 'h') >> (hex_parser<8>{}[unpack_color] | hex_parser<6>{}[unpack_color]) >> -x3::lit('&')));

template<typename Parser, typename T>
bool do_try_parse(std::string_view str, Parser parser, T *out) {
	if (str.empty()) return false;

	T res;
	auto cstr = str.data(), end = str.data() + str.size();

	bool parsed = x3::parse(cstr, end, parser, res);
	if (parsed && cstr == end) {
		*out = res;
		return true;
	}
	return false;
}

} // namespace

namespace agi {
namespace parser {
	bool parse(Color &dst, std::string_view str) {
		return do_try_parse(str, css_color | ass_color, &dst);
	}
}

namespace {
auto const tok_whitespace = x3::omit[+x3::ascii::space];
auto const tok_ovr_start = x3::lit('{');
auto const tok_ovr_end = x3::lit('}');
auto const tok_tag_start = x3::lit('\\');
auto const tok_open = x3::lit('(');
auto const tok_close = x3::lit(')');
auto const tok_line_break = (x3::lit('\\') >> x3::ascii::char_("nNh"));
auto const tok_tag_name
	// These two need to be special-cased because there's nothing separating the tag name from the argument
	= x3::lit('r')
	| x3::lit("fn")
	| (x3::ascii::char_("a-z0-9") >> *x3::ascii::char_("a-z"))
	;
 }

namespace ass {
	std::vector<DialogueToken> TokenizeDialogueBody(std::string_view str, bool karaoke_templater) {
		if (str.empty()) return {};

		using namespace DialogueTokenType;
		using x3::ascii::char_;

		enum class State { initial, override_block, argument, tag_start };
		State state = State::initial;
		int type = TEXT;
		int paren_depth = 0;

		auto emit = [&](int token) {
			return [&, token](auto&) { type = token; };
		};
		auto transition = [&](int token, State next) {
			return [&, token, next](auto&) { type = token; state = next; };
		};
		auto begin_override = [&](auto&) {
			type = OVR_BEGIN;
			state = State::override_block;
			paren_depth = 0;
		};
		auto open_paren = [&](auto&) {
			type = OPEN_PAREN;
			++paren_depth;
			state = State::argument;
		};
		auto close_paren = [&](auto&) {
			if (paren_depth <= 1)
				state = State::override_block;
			if (paren_depth == 0) {
				type = ERROR;
			} else {
				type = CLOSE_PAREN;
				--paren_depth;
			}
		};

		auto const karaoke = x3::eps(karaoke_templater) >> (
			  x3::omit['!' >> *(x3::char_ - '!') >> '!']    [emit(KARAOKE_TEMPLATE)]
			| x3::omit['$' >> +x3::ascii::char_("a-zA-Z_")] [emit(KARAOKE_VARIABLE)]);

		auto const initial
			= tok_line_break [emit(LINE_BREAK)]
			| tok_ovr_start  [begin_override]
			| karaoke
			| x3::char_      [emit(TEXT)]
			;

		auto const override_block
			= tok_ovr_start  [emit(ERROR)]
			| tok_ovr_end    [transition(OVR_END, State::initial)]
			| tok_tag_start  [transition(TAG_START, State::tag_start)]
			| tok_whitespace [emit(WHITESPACE)]
			| karaoke
			| x3::char_      [emit(COMMENT)]
			;

		auto const argument
			= tok_ovr_start  [emit(ERROR)]
			| tok_ovr_end    [transition(OVR_END, State::initial)]
			| tok_open       [open_paren]
			| tok_close      [close_paren]
			| tok_tag_start  [transition(TAG_START, State::tag_start)]
			| x3::lit(',')   [emit(ARG_SEP)]
			| tok_whitespace [emit(WHITESPACE)]
			| karaoke
			| x3::char_      [emit(ARG)]
			;

		auto const tag_begin
			= tok_whitespace [emit(WHITESPACE)]
			| tok_tag_name   [transition(TAG_NAME, State::argument)]
			| tok_tag_start  [transition(TAG_START, State::tag_start)]
			| tok_ovr_end    [transition(OVR_END, State::initial)]
			| karaoke
			| x3::char_      [transition(COMMENT, State::override_block)]
			;

		char const *first = str.data();
		char const *last = first + str.size();
		std::vector<DialogueToken> data;
		while (first != last) {
			auto start = first;
			bool matched = false;
			switch (state) {
				case State::initial:        matched = x3::parse(first, last, initial);        break;
				case State::override_block: matched = x3::parse(first, last, override_block); break;
				case State::argument:       matched = x3::parse(first, last, argument);       break;
				case State::tag_start:      matched = x3::parse(first, last, tag_begin);      break;
			}

			// It should be impossible to fail to parse since every state ends in a match-all
			if (!matched || first == start)
				throw agi::InternalError("Failed to tokenize dialogue");

			size_t len = first - start;
			if (data.empty() || data.back().type != type)
				data.push_back(DialogueToken{type, len});
			else
				data.back().length += len;
		}
		return data;
	}
}

namespace util {
	// from util.h
	bool try_parse(std::string_view str, double *out) {
		return do_try_parse(str, x3::double_, out);
	}

	bool try_parse(std::string_view str, int *out) {
		return do_try_parse(str, x3::int_, out);
	}
}
}
