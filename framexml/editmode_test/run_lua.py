#!/usr/bin/env python3
"""Run Lua files in one state with the system liblua 5.3 (the game server has
the library but no lua binary). Usage: run_lua.py file1.lua [file2.lua ...]
Files run in order in one state; exit code 1 on the first error."""
import ctypes
import sys

L = ctypes.CDLL('liblua5.3.so.0')
L.luaL_newstate.restype = ctypes.c_void_p
L.luaL_openlibs.argtypes = [ctypes.c_void_p]
L.luaL_loadbufferx.argtypes = [ctypes.c_void_p, ctypes.c_char_p, ctypes.c_size_t,
                               ctypes.c_char_p, ctypes.c_char_p]
L.luaL_loadbufferx.restype = ctypes.c_int
L.lua_pcallk.argtypes = [ctypes.c_void_p, ctypes.c_int, ctypes.c_int, ctypes.c_int,
                         ctypes.c_void_p, ctypes.c_void_p]
L.lua_pcallk.restype = ctypes.c_int
L.lua_tolstring.argtypes = [ctypes.c_void_p, ctypes.c_int, ctypes.c_void_p]
L.lua_tolstring.restype = ctypes.c_char_p

state = ctypes.c_void_p(L.luaL_newstate())
L.luaL_openlibs(state)
for path in sys.argv[1:]:
    with open(path, 'rb') as f:
        src = f.read()
    rc = L.luaL_loadbufferx(state, src, len(src), ('@' + path).encode(), None)
    if rc == 0:
        rc = L.lua_pcallk(state, 0, 0, 0, None, None)
    if rc != 0:
        msg = L.lua_tolstring(state, -1, None)
        print('ERROR in %s: %s' % (path, msg.decode('utf-8', 'replace') if msg else '?'))
        sys.exit(1)
sys.stdout.flush()
