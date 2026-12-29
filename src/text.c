/*
 * SPDX-License-Identifier: LGPL-3.0-only
 *
 * Copyright (C) 2026 Corey Pennycuff
 *
 * This file is part of Ghoti.io Defiant Storage.
 *
 * Ghoti.io Defiant Storage is free software: you can redistribute it and/or
 * modify it under the terms of the GNU Lesser General Public License version
 * 3 as published by the Free Software Foundation.
 *
 * Ghoti.io Defiant Storage is distributed in the hope that it will be useful,
 * but WITHOUT ANY WARRANTY; without even the implied warranty of
 * MERCHANTABILITY or FITNESS FOR A PARTICULAR PURPOSE.  See the GNU Lesser
 * General Public License for more details.
 *
 * You should have received a copy of the GNU Lesser General Public License
 * along with this program.  If not, see <https://www.gnu.org/licenses/>.
 */

/**
 * @file
 *
 * The one fold the text predicates compare by (query.h, "Text predicates"):
 * NFC of the full default case folding of the NFD of the text. It works on
 * code points, not on UTF-8, so that no run of combining marks a stored text
 * may hold is too long for it.
 */

#include "model_internal.h"

#include <ghoti.io/cutil/allocator.h>
#include <ghoti.io/unicode/case.h>
#include <ghoti.io/unicode/norm.h>
#include <ghoti.io/unicode/utf.h>
#include <string.h>

/* Far above what GDEFSTOR_MODEL_MAX_VALUE_BYTES of text can expand to. */
#define FOLD_MAX_BYTES ((size_t)512 * 1024 * 1024)

/* One step of the fold: NFD, the case folding, or NFC. */
enum { STEP_NFD = 0, STEP_FOLD, STEP_NFC };

static GUNI_Result step(int which, const uint32_t * in, size_t n,
    const GUNI_Limits * limits, uint32_t * out, size_t cap, size_t * len) {
  if (which == STEP_FOLD) {
    return guni_case_fold(in, n, false, limits, out, cap, len);
  }
  return guni_normalize(which == STEP_NFD ? GUNI_NFD : GUNI_NFC, in, n,
      limits, out, cap, len);
}

GDEFSTOR_Result gdefstor_text_fold(const GDEFSTOR_Allocator * alloc,
    const uint8_t * text, size_t len, uint8_t ** out, size_t * out_len) {
  uint32_t * cp = NULL;
  uint8_t * bytes;
  size_t n = 0;
  size_t i = 0;
  size_t used = 0;
  int which;
  GUNI_Limits limits;
  if (out == NULL || out_len == NULL) {
    return GDEFSTOR_ERR_INVALID;
  }
  *out = NULL;
  *out_len = 0;
  if (!gdefstor_model_utf8_ok(text, len)) {
    return GDEFSTOR_ERR_INVALID;
  }
  if (len > FOLD_MAX_BYTES / 64) {
    return GDEFSTOR_ERR_LIMIT;
  }
  if (alloc == NULL) {
    alloc = gdefstor_allocator_default();
  }
  guni_limits_default(&limits);
  limits.max_text_bytes = FOLD_MAX_BYTES;
  if (len > 0) {
    cp = (uint32_t *)gdefstor_mem(alloc, len * sizeof *cp);
    if (cp == NULL) {
      return GDEFSTOR_ERR_OOM;
    }
    while (i < len) {
      bool valid = false;
      i += guni_utf8_decode((const char *)text + i, len - i, &cp[n], &valid);
      n += 1;
    }
  }
  for (which = STEP_NFD; which <= STEP_NFC && n > 0; which++) {
    uint32_t * next;
    size_t want = 0;
    size_t got = 0;
    /* Ask for the length, then write it. */
    GUNI_Result r = step(which, cp, n, &limits, NULL, 0, &want);
    if (r != GUNI_OK && r != GUNI_ERR_LIMIT) {
      gcu_allocator_free(alloc, cp);
      return GDEFSTOR_ERR_INTERNAL;
    }
    if (want == 0 || want > FOLD_MAX_BYTES / sizeof *next) {
      gcu_allocator_free(alloc, cp);
      return GDEFSTOR_ERR_LIMIT;
    }
    next = (uint32_t *)gdefstor_mem(alloc, want * sizeof *next);
    if (next == NULL) {
      gcu_allocator_free(alloc, cp);
      return GDEFSTOR_ERR_OOM;
    }
    r = step(which, cp, n, &limits, next, want, &got);
    gcu_allocator_free(alloc, cp);
    cp = next;
    n = got;
    if (r != GUNI_OK) {
      gcu_allocator_free(alloc, cp);
      return GDEFSTOR_ERR_INTERNAL;
    }
  }
  bytes = (uint8_t *)gdefstor_mem(alloc, n * GUNI_UTF8_MAX_LENGTH + 1);
  if (bytes == NULL) {
    gcu_allocator_free(alloc, cp);
    return GDEFSTOR_ERR_OOM;
  }
  for (i = 0; i < n; i++) {
    used += guni_utf8_encode(cp[i], (char *)bytes + used);
  }
  bytes[used] = 0;
  gcu_allocator_free(alloc, cp);
  *out = bytes;
  *out_len = used;
  return GDEFSTOR_OK;
}

int gdefstor_model_text_holds(int op, const uint8_t * hay, size_t hay_len,
    const uint8_t * needle, size_t needle_len) {
  size_t last;
  size_t i;
  if (needle_len == 0) {
    return 1;
  }
  if (needle_len > hay_len) {
    return 0;
  }
  last = op == GDEFSTOR_QUERY_STARTS_WITH ? 0 : hay_len - needle_len;
  for (i = 0; i <= last; i++) {
    if (memcmp(hay + i, needle, needle_len) == 0) {
      return 1;
    }
  }
  return 0;
}
