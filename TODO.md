# Open work

Everything from the TODO.fix (110 executed plans) and TODO.remaining
(10 closed items) boards has shipped or was closed as measured-dead —
those files are removed from the tree and preserved in git history
(release v1.1.2-era `main` has the full set). This file tracks what
is genuinely still open, with pointers.

## Library

- **Roadmap candidates (filed 2026-12-18, deep audit)** — all closed
  (2026-12-19): #2375 fixed in v1.10.3 (#2380); #2376/#2377
  re-measured at 1.10.3 (append 1.07x, set-attr 1.01x, entity-laden
  HTML 2.60x; attr-heavy 0.99x and M1 traversal 0.88x remain parity —
  levers tried, no gain); leptris-py#424 fixed (#426/#427);
  leptris-ruby#722 closed. Measured numbers: `docs/MISSION-PLAN.md`;
  board: `TODO.ROADMAP.md`.
- **Document node** — RESOLVED (2026-12-18 audit):
  `LEPTRIS_NODE_TYPE_DOCUMENT` exists (src/leptris/dom/document_node.h)
  and the generic expansion works —
  `count(/descendant-or-self::node()/child::node())` returns 4 on
  `<r><a x="1">t</a><b/></r>`.

## Bindings

- **Rust: serde interop** — deferred until a consumer asks for it
  (TODO.remaining/05 closure note, git history).
- **Rust: crates.io publishing** — DONE: publish workflow shipped
  (.github/workflows/rust-release.yml) with crates.io trusted
  publishing; the `leptris` crate (1.10.0) and `leptris-descriptor`
  are published.
- **leptris (py)** — own repo, own pin, wheels shipping since 1.3.x
  (trusted publishing is set up; releases dispatch from leptris-py).
  Binding-face roadmap candidate leptris-py#424 (Traversal vs ElementTree
  0.34x) — CLOSED: leptris-py#426/#427 flip it to 1.50x on CI (3.02 vs
  4.52 µs); site campaign refreshed (leptris.github.io#230).
- **leptris-ruby** — release bump computes major/minor/patch from the
  current version (fixed in their release.yml). Binding-face roadmap
  candidates: leptris-ruby#722 (expanded-name NS-heavy reads 0.69x vs
  moxml; native-loop traversal 0.5x vs ox).

## Adjacent repos

- **leptris-ruby** — release bump now computes major/minor/patch
  from the current version (fixed in their release.yml).
