;; notraptool refuses this module: function 1 calls function 1, not function 0.
(module
  (func (result i64) i64.const 0)
  (func (result i64) call 1))
