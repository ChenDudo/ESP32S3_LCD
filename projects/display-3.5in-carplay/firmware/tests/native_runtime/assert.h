#pragma once
// Native regression exits on any failed assertion; no CRT installation needed.
#define assert(x) do { if (!(x)) __builtin_trap(); } while (0)
