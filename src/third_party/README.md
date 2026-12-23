# Third-party code

`lua` holds the files of [Lua 5.5.1](https://www.lua.org/ftp/lua-5.5.1.tar.gz)
(SHA-256 `1c4b4068d67061f2a2231ad2b5422e77acea1487ea9890f6320af614f4373dce`) that
cheat scripts need, unmodified. The licence is at the end of `lua/lua.h`. The
libraries for files, the system, strings and coroutines were left out, and so
was the reader for compiled scripts. `src/cheats/lua_unit.c` compiles it all.

To update, replace the files with the same ones from a newer release. Nothing
here is formatted, linted or edited.
