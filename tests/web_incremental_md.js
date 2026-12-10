/**
 * @file tests/web_incremental_md.js
 * @created 2026-12-10
 * @modified 2026-12-10
 * @license MIT (FreeHand contributors)
 *
 * @summary
 *   Verifies that splitMarkdownBlocks() produces byte-identical HTML to markdown() across
 *   paragraphs, fenced code blocks, lists, blockquotes, tables, display math, and incremental streaming.
 *
 * @role        web-unit-test
 * @invariants  offline | zero external packages | exact parity with markdown()
 * @connects    src/freehand/web/md.js -> this
 * @depends
 *   - node:assert: strict equality assertions.
 *   - node:fs & node:vm: loads md.js in an isolated VM context.
 * @verified_by node tests/web_incremental_md.js
 */
"use strict";

const assert = require("node:assert/strict");
const fs = require("node:fs");
const path = require("node:path");
const vm = require("node:vm");

const mdPath = path.join(__dirname, "..", "src", "freehand", "web", "md.js");
const context = vm.createContext({ URL, setTimeout, clearTimeout });
vm.runInContext(fs.readFileSync(mdPath, "utf8"), context, { filename: "md.js" });

function incrementalHtml(source) {
  const { completed, tail } = context.splitMarkdownBlocks(source);
  const parts = completed.map((block) => context.markdown(block));
  if (tail) parts.push(context.markdown(tail));
  return parts.filter(Boolean).join("\n");
}

const sample = [
  "# Heading One",
  "",
  "First paragraph with **bold**, `inline code`, and $x^2 + y^2$.",
  "",
  "```python",
  "def compute(n):",
  "    return n * 2",
  "```",
  "",
  "> A quoted line",
  "> second quoted line",
  "",
  "| Col A | Col B |",
  "| --- | --- |",
  "| 1 | 2 |",
  "| 3 | 4 |",
  "",
  "- item one",
  "  - nested item",
  "",
  "- item two after blank",
  "",
  "$$",
  "\\int_0^1 x^2 \\, dx = \\frac{1}{3}",
  "$$",
  "",
  "Final trailing paragraph still streaming...",
].join("\n");

assert.equal(incrementalHtml(sample), context.markdown(sample), "full sample mismatch");

// Stream prefix-by-prefix to guarantee monotonicity and exact parity at every step.
let previousCompleted = [];
for (let len = 1; len <= sample.length; len += 7) {
  const prefix = sample.slice(0, len);
  const { completed, tail } = context.splitMarkdownBlocks(prefix);
  assert.ok(completed.length >= previousCompleted.length, `non-monotonic blocks at len=${len}`);
  for (let i = 0; i < previousCompleted.length; i++) {
    assert.equal(completed[i], previousCompleted[i], `frozen block ${i} mutated at len=${len}`);
  }
  previousCompleted = completed;
  assert.equal(incrementalHtml(prefix), context.markdown(prefix), `stream mismatch at len=${len} (tail=${tail.length})`);
}

const { completed } = context.splitMarkdownBlocks(sample);
assert.ok(completed.length >= 6, `expected >= 6 frozen blocks, got ${completed.length}`);
console.log(`web_incremental_md.js: OK (${completed.length} frozen blocks verified across streaming prefixes)`);
