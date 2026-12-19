#!/usr/bin/env python3
"""Run quickkeybind_test.lua in a real Lua 5.1 (lupa) against the live module.

usage: python run_test.py
"""
import os
import sys
from lupa import lua51

HERE = os.path.dirname(os.path.abspath(__file__))
L = lua51.LuaRuntime(unpack_returned_tuples=True)
L.globals().MODULE = os.path.join(HERE, '..', '..', 'CenturionQuickKeybind.lua')
L.execute(open(os.path.join(HERE, 'quickkeybind_test.lua'), encoding='utf-8').read())
print(L.globals().OUT)
sys.exit(1 if L.globals().FAILED else 0)
