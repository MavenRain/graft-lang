;; notraptool refuses this module: i64.div_s (0x7F) is not in src/wasmop.h.
(module (func (param i64 i64) (result i64) local.get 0 local.get 1 i64.div_s))
