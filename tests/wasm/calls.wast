;; Copyright (C) 2027 René Rebe <rene@exactco.de>
;; SPDX-License-Identifier: GPL-2.0-only
;; A call in front of the end keeps its frame: an endless recursion reaches the end of the stack

(module
  (type $proc (func))
  (type $num (func (param i32) (result i32)))
  (table $t 20 funcref)  ;; more than a closed table turned into a switch
  (elem (i32.const 0) $self $a $b)
  (table $small 1 funcref)
  (elem (table $small) (i32.const 0) func $closed)
  (elem declare func $ref)
  (func $self (export "self") (call_indirect $t (type $proc) (i32.const 0)))
  (func $a (export "mutual") (call_indirect $t (type $proc) (i32.const 2)))
  (func $b (return (call_indirect $t (type $proc) (i32.const 1))))
  (func $closed (export "closed") (call_indirect $small (type $proc) (i32.const 0)))
  (func $ref (export "ref") (call_ref $proc (ref.func $ref)))
  (func $direct (export "direct") (param i32) (result i32)
    (if (result i32) (local.get 0) (then (call $direct (local.get 0))) (else (i32.const 0))))
)
(assert_exhaustion (invoke "self") "call stack exhausted")
(assert_exhaustion (invoke "mutual") "call stack exhausted")
(assert_exhaustion (invoke "closed") "call stack exhausted")
(assert_exhaustion (invoke "ref") "call stack exhausted")
(assert_exhaustion (invoke "direct" (i32.const 1)) "call stack exhausted")
