// rivr - JavaScript Temporal: its objects
// Copyright (C) 2027 René Rebe <rene@exactco.de>
// SPDX-License-Identifier: GPL-2.0-only
//
// Part of jsjit.h, included there.
#pragma once

#include "examples/vm/vm_temporal.h"

enum class TemporalKind : u8 { Instant, ZonedDateTime, PlainDate, PlainTime, PlainDateTime, PlainYearMonth, PlainMonthDay, Duration };

// What an object of any of the classes has; the kind tells which members count
struct JSTemporal {
  TemporalKind kind = TemporalKind::Instant;
  temporal::Calendar calendar = temporal::Calendar::Iso;
  temporal::Zone zone;
  temporal::Int ns = 0;
  temporal::DateTime iso;
  temporal::Duration duration{};
};

inline const JSTemporal* asTemporal(JSVal v) { return asNativeVal<JSTemporal, NK_TEMPORAL>(v); }
inline const JSTemporal* asTemporal(JSVal v, TemporalKind kind) {
  const JSTemporal* const t = asTemporal(v);
  return t && t->kind == kind ? t : nullptr;
}
JSVal natDateToTemporalInstant(JSRuntime* rt, JSVal th, const JSVal*, u32);
