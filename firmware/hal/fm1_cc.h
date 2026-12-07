/* SPDX-License-Identifier: GPL-3.0-only
 * Copyright (C) 2026 Leo Kuroshita (@kurogedelic), Hügelton Instruments */
/* FM1_INLINE: register helpers that must inline into their caller, so the
 * SFR access sequence (and its timing, in ISRs and IRQ-off sections) is the
 * one written at the call site; -Os would otherwise out-line a helper with
 * several callers. RAM-resident code (.ram_text) may only use these, never
 * a called helper (build.py checks .ram_text for calls). */
#pragma once

/* Target board: 0 = Hügelton FM-1 (default), 1 = M-Vave SMK-37 Pro (-DBOARD_SMK37=1 from build.py).
 * Same AC791N (AC7911B) SoC, SPL, SFC cipher, USB and ES8388 codec; different GPIO/key/LED/LCD wiring
 * and flash partition map above the app area. SMK_MODEL (-DSMK_MODEL from build.py MODEL=elite / mke)
 * is the model string in the package identity, the update loader name and the update record ("SMK-37 Pro"
 * default, "SMK-37 Elite", "MKE-P37"): the hardware is the same, only the string changes so the stock
 * updater accepts that unit's factory package. */
#ifndef BOARD_SMK37
#define BOARD_SMK37 0
#endif
#ifndef SMK_MODEL
#define SMK_MODEL "SMK-37 Pro"
#endif

#define FM1_INLINE static inline __attribute__((always_inline))
