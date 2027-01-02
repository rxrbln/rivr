;; Copyright (C) 2027 René Rebe <rene@exactco.de>
;; SPDX-License-Identifier: GPL-2.0-only
;; The minimum and maximum of a signaling NaN are quiet, in both tiers and in every lane

(module
  (func (export "min32") (param f32 f32) (result f32) (f32.min (local.get 0) (local.get 1)))
  (func (export "max32") (param f32 f32) (result f32) (f32.max (local.get 0) (local.get 1)))
  (func (export "min64") (param f64 f64) (result f64) (f64.min (local.get 0) (local.get 1)))
  (func (export "max64") (param f64 f64) (result f64) (f64.max (local.get 0) (local.get 1)))
  (func (export "min32x4") (param v128 v128) (result v128) (f32x4.min (local.get 0) (local.get 1)))
)
(assert_return (invoke "min32" (f32.const nan:0x200000) (f32.const 1)) (f32.const nan:arithmetic))
(assert_return (invoke "min32" (f32.const 1) (f32.const -nan:0x1)) (f32.const nan:arithmetic))
(assert_return (invoke "max32" (f32.const nan:0x200000) (f32.const -0)) (f32.const nan:arithmetic))
(assert_return (invoke "max32" (f32.const inf) (f32.const nan:0x200000)) (f32.const nan:arithmetic))
(assert_return (invoke "min64" (f64.const nan:0x4000000000000) (f64.const 1)) (f64.const nan:arithmetic))
(assert_return (invoke "max64" (f64.const 1) (f64.const nan:0x1)) (f64.const nan:arithmetic))
(assert_return (invoke "min32" (f32.const -0) (f32.const 0)) (f32.const -0))
(assert_return (invoke "max64" (f64.const -0) (f64.const 0)) (f64.const 0))
(assert_return (invoke "min32x4" (v128.const f32x4 nan:0x200000 1 2 -0) (v128.const f32x4 1 nan:0x200000 3 0))
  (v128.const f32x4 nan:arithmetic nan:arithmetic 2 -0))
