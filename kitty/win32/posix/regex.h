/*
 * regex.h: part of Silkie's POSIX layer for Windows, see _kitty_posix.h
 * Copyright (C) 2026 Bitaskáld
 *
 * Distributed under terms of the GPL3 license.
 *
 * The CRT has no POSIX regular expressions. PCRE2's POSIX wrapper provides
 * regcomp() and friends (it renames them to pcre2_regcomp() and so on).
 */

#pragma once
#include "_kitty_posix.h"
#define PCRE2_STATIC 1
#include <pcre2posix.h>
