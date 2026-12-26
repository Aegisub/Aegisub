// Copyright (c) 2026, Aegisub Project http://www.aegisub.org/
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

#include <main.h>

#include <libaegisub/lua/utils.h>

#include <lua.hpp>
#include <string>

namespace {
class lagi_lua_utils : public ::testing::Test {
protected:
	lua_State *L = nullptr;

	void SetUp() override {
		L = lua_open();
		ASSERT_NE(nullptr, L);
	}

	void TearDown() override {
		if (L) lua_close(L);
	}

	/// Add a stack trace outside of any function, so only the message is left
	std::string add_stack_trace(std::string const& message) {
		lua_pushcfunction(L, agi::lua::add_stack_trace);
		agi::lua::push_value(L, message);
		lua_call(L, 1, 1);
		auto ret = agi::lua::get_string(L, -1);
		lua_pop(L, 1);
		return ret;
	}
};
}

TEST_F(lagi_lua_utils, stack_trace_strips_location) {
	EXPECT_EQ("attempt to index a nil value", add_stack_trace("[string \"test.lua\"]:123: attempt to index a nil value"));
	EXPECT_EQ("a", add_stack_trace("[string \"test.lua\"]:7: a"));
	EXPECT_EQ("a", add_stack_trace("[string \"test.lua\"]:1234567890: a"));
	EXPECT_EQ("a", add_stack_trace("[string \"\"]:1: a"));
	EXPECT_EQ("a\n b", add_stack_trace("[string \"Ünï [1] (2).lua\"]:12: a\n b"));
	EXPECT_EQ("", add_stack_trace("[string \"test.lua\"]:12: "));
	// Only the first one is the location of the error
	EXPECT_EQ("error in [string \"b.lua\"]:9: a", add_stack_trace("[string \"a.lua\"]:5: error in [string \"b.lua\"]:9: a"));
	EXPECT_EQ("[string \"b.lua\"]:9: a", add_stack_trace("[string \"a.lua\"]:5: [string \"b.lua\"]:9: a"));
}

TEST_F(lagi_lua_utils, stack_trace_keeps_other_messages) {
	for (auto message : {
		"", "a", "[string", "[string \"", "[string \"]:1: a", "[string \"test.lua\"]", "[string \"test.lua\"]:", "[string \"test.lua\"]:12",
		"[string \"test.lua\"]:12:", "[string \"test.lua\"]:12:a", "[string \"test.lua\"]:12 a", "[string \"test.lua\"]:: a",
		"[string \"test.lua\"]: a", "[string \"test.lua\"]:1a: a", "[string \"test.lua\"]:-1: a", "[string \"test.lua\"]:\xD9\xA1: a",
		"[string 'test.lua']:12: a", "test.lua:12: a", " [string \"test.lua\"]:12: a", "a [string \"test.lua\"]:12: b"
	})
		EXPECT_EQ(message, add_stack_trace(message));
}

TEST_F(lagi_lua_utils, stack_trace_of_script) {
	std::string const script = "local function index(value)\n\treturn value.key + 1\nend\nindex(nil)\n";
	lua_pushcfunction(L, agi::lua::add_stack_trace);
	ASSERT_EQ(0, luaL_loadbuffer(L, script.data(), script.size(), "test.lua"));
	ASSERT_NE(0, lua_pcall(L, 0, 0, -2));
	EXPECT_EQ("    File \"test.lua\", line 4\n<main>\n    File \"test.lua\", line 2\nindex\nattempt to index local 'value' (a nil value)",
		agi::lua::get_string(L, -1));
}
