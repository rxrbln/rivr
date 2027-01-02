;; Copyright (C) 2027 René Rebe <rene@exactco.de>
;; SPDX-License-Identifier: GPL-2.0-only
;; An imported tag has the same type, not only the same parameters

(module
  (rec (type $a (func (param i32))) (type $b (func (param i32))))
  (tag (export "b") (type $b))
  (tag (export "plain") (param i32))
)
(register "m")
(module
  (rec (type $a (func (param i32))) (type $b (func (param i32))))
  (import "m" "b" (tag (type $b)))
  (import "m" "plain" (tag (param i32)))
)
(assert_unlinkable
  (module (rec (type $a (func (param i32))) (type $b (func (param i32)))) (import "m" "b" (tag (type $a))))
  "incompatible import type")
(assert_unlinkable (module (import "m" "b" (tag (param i32)))) "incompatible import type")

;; The exceptions of old and those of the standard do not go together in one module
(module (tag $e) (func try throw $e catch $e end))
(module (func (try_table)))
(assert_invalid (module (func try end) (func (try_table))) "legacy exception handling")
(assert_invalid (module (func (param exnref)) (func try end)) "legacy exception handling")
(assert_invalid (module (global exnref (ref.null exn)) (func try end)) "legacy exception handling")
(assert_invalid (module (func (local nullexnref) try end)) "legacy exception handling")
(assert_invalid (module (func try end (drop (ref.null noexn)))) "legacy exception handling")
