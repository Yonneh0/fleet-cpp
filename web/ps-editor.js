// web/ps-editor.js — the studio editor component (SPEC#editor-codemirror-core).
//
// The viewer's read mode stays exactly as the read path built it; this module
// is the mode, not a second page. One instance per column: it mounts the
// vendored CodeMirror view inside #ps-editor, wears a pending gutter band
// (#ps-editor-gutter) that states what changed against the base text the
// instance was opened with, and speaks its own condition in #ps-editor-status.
//
// The component never touches the wire. A save hands the whole buffer back to
// the page through the handle it returns; the page owns the doors (file/set
// then commit) and the record that follows the write, never the other way
// around.
//
// Bounds (SPEC#editor-cost-bounds): a buffer over 2 MB opens
// read-only with the reason in words; the vendored CodeMirror build is the
// single-file ESM under web/vendor/ and is imported from here and nowhere
// else in the tree.

var EDIT_BOUND_BYTES = 2 * 1024 * 1024;
var MARKER_DEBOUNCE_MS = 250;

var vendored = null;
function bundle() {
  if (!vendored) vendored = import("./vendor/codemirror-6.0.2.esm.js");
  return vendored;
}

// The pending band counts lines that differ from the base text the instance
// was opened with, plus the length of the tail either side grew or shrank.
// It is a band, not a blame: the commit record says whose change it was.
function changedLines(base, next) {
  var a = base.split("\n");
  var b = next.split("\n");
  var n = 0;
  var common = Math.min(a.length, b.length);
  for (var i = 0; i < common; i++) if (a[i] !== b[i]) n++;
  return n + Math.abs(a.length - b.length);
}

export function open(host, opts) {
  var rel = opts.rel;
  var text = typeof opts.text === "string" ? opts.text : "";
  var bound = text.length > EDIT_BOUND_BYTES;

  var edge = document.createElement("div");
  edge.id = "ps-editor";
  var band = document.createElement("div");
  band.id = "ps-editor-gutter";
  band.className = "note";
  var say = document.createElement("div");
  say.id = "ps-editor-status";
  say.className = "note";
  var cmHost = document.createElement("div");
  edge.appendChild(band);
  edge.appendChild(say);
  edge.appendChild(cmHost);
  while (host.firstChild) host.removeChild(host.firstChild);
  host.appendChild(edge);

  var handle = { rel: rel, view: null };
  handle.text = function () {
    return handle.view ? handle.view.state.doc.toString() : text;
  };
  handle.close = function () {
    if (handle.view) {
      try {
        handle.view.destroy();
      } catch (e) {
        /* a destroyed view has nothing left to destroy */
      }
      handle.view = null;
    }
  };

  function wear(n) {
    band.textContent =
      n === 0
        ? "no pending change against base"
        : "pending: " + n + " line(s) changed against base";
  }

  if (bound) {
    say.textContent = rel + " — over the 2 MB edit bound; open read-only";
    wear(0);
    var pre = document.createElement("pre");
    pre.textContent = text;
    cmHost.appendChild(pre);
    return handle;
  }

  bundle().then(
    function (mod) {
      handle.view = new mod.EditorView({
        doc: text,
        extensions: [mod.basicSetup],
        parent: cmHost,
      });
      say.textContent = rel + " — editing";
      var timer = null;
      var rewear = function () {
        if (timer) clearTimeout(timer);
        timer = setTimeout(function () {
          timer = null;
          wear(changedLines(text, handle.view.state.doc.toString()));
        }, MARKER_DEBOUNCE_MS);
      };
      handle.view.dom.addEventListener("input", rewear);
      wear(0);
    },
    function (err) {
      say.textContent = rel + " — the vendored editor did not load: " + String(err);
    },
  );

  return handle;
}