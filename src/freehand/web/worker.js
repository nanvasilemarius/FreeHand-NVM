/**
 * @file src/freehand/web/worker.js
 * @created 2026-12-10
 * @modified 2026-12-10
 * @license MIT (FreeHand contributors)
 *
 * @summary
 *   Dedicated browser Web Worker that formats large unified diffs and large source-code previews
 *   off the UI main thread so scrolling and typing remain lag-free.
 *
 * @role        web-ui-worker
 * @invariants  zero DOM access | deterministic HTML output matching md.js | monotonic request ids
 * @connects    src/freehand/web/md.js -> this -> src/freehand/web/app.js & workbench.js
 * @depends
 *   - md.js: pure string-to-HTML diffHtml() and codeBlock() formatters.
 * @verified_by tests/web_incremental_md.js
 */
"use strict";

importScripts("md.js");

self.onmessage = (event) => {
  const payload = event.data || {};
  const requestId = payload.id;
  try {
    if (payload.kind === "diffHtml") {
      const html = diffHtml(payload.patch || "", Boolean(payload.split));
      self.postMessage({ id: requestId, ok: true, html });
      return;
    }
    if (payload.kind === "codeBlock") {
      const html = codeBlock(payload.code || "", payload.lang || "");
      self.postMessage({ id: requestId, ok: true, html });
      return;
    }
    self.postMessage({ id: requestId, ok: false, error: "Unsupported worker format kind" });
  } catch (error) {
    self.postMessage({ id: requestId, ok: false, error: String(error && error.message ? error.message : error) });
  }
};
