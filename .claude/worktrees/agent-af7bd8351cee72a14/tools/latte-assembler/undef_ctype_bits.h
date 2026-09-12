// Force-included ahead of every translation unit.
//
// Cygwin/newlib's <ctype.h> defines the character-class bits as bare
// single-letter macros: _U _L _N _S _P _C _X _B. decaf-emu's bitfield macros
// build member names by pasting an underscore onto a field name, so a field
// called "X" becomes the identifier _X - which the preprocessor then rewrites
// to 0100. That is what
//
//   BITFIELD_ENTRY(0, 32, float, X)   // latte_registers_sq.h
//
// trips over: "expected unqualified-id before numeric constant".
//
// decaf-emu is normally built against MSVC or glibc, where these are not
// macros, so this is purely an artifact of building it under Cygwin.
//
// Pull ctype.h in first, then drop the classification macros (so the real
// library functions are used instead - they are declared in the same header
// and behave identically), and finally drop the bits themselves.

#pragma once

#include <ctype.h>

// libstdc++'s <bits/ctype_base.h> *uses* _U/_L/_N/_S/_P/_C/_X/_B to build
// ctype_base's mask constants, so they have to still be defined when it is
// parsed. Pull the standard headers that drag it in before undefining
// anything, otherwise the cure is worse than the disease.
#include <locale>
#include <string>
#include <iostream>
#include <sstream>

#undef ispunct
#undef isalnum
#undef isprint
#undef iscntrl
#undef isblank
#undef ispunct_l
#undef isalnum_l
#undef isprint_l
#undef iscntrl_l
#undef isblank_l
#undef isascii
#undef toascii
#undef isascii_l
#undef toascii_l

#undef _U
#undef _L
#undef _N
#undef _S
#undef _P
#undef _C
#undef _X
#undef _B
