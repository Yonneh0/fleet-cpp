/* fleet auth — ONE token-entry module for every fleet page (board :9120, the
 * project studio, and the coming webd :9122). The page declares its probe BEFORE
 * this file loads — window.FLEET_AUTH_PROBE = '/api/board' — and gates its boot
 * behind fleetAuth.ready(), so a locked page issues ZERO API calls (rule 1): no
 * board fetches, no 401 spray across the ring, nothing.
 *
 * Contract (lead-ruled, OQ-A1):
 *   fleetAuth.ready(cb)  — cb fires ONLY when a token is held AND validated;
 *                          already unlocked => scheduled (microtask), never polling.
 *   fleetAuth.token()    — string | null; the page's ONLY read path, from here on.
 *   fleetAuth.status()   — 'locked' | 'ok' | 'auth' | 'down' | 'nodoc'.
 *   fleetAuth.relock()   — a page that receives a 401 on its OWN fetch calls this:
 *                          the held token is cleared, status() says 'auth', the card
 *                          returns. status() is a LIVE truth, not a load-time
 *                          snapshot: it changes only through this module's paths
 *                          (init validation, submit, relock). The module does NOT
 *                          intercept page fetches, so a mid-session 401 is invisible
 *                          to it until a page calls relock() — that is the module's
 *                          one honest limit, stated here so no page has to guess.
 *
 * Probe taxonomy (lead ruling, the nodoc split):
 *   'ok'    — 200: the door exists and the secret is held.
 *   'auth'  — 401: YOUR secret is wrong. Never means "our door is missing".
 *   'nodoc' — 404/405/501: a LIVE server answering that it has NO such door.
 *             The name-the-missing-door law (projectsvc.hpp:117-123) in one word;
 *             the card says "no door here" (three words, G15). The door's own body
 *             words do NOT win: they are prose this page must not carry (G15).
 *   'down'  — any other HTTP status, OR a thrown fetch. A transport failure never
 *             carries a status, so none is guessed: 'down' is the thrown-fetch word,
 *             never a status reading. (A 404 is NOT 'down': the machine is up.)
 *   ready() fires only on 'ok' — a page cannot proceed without its door. status()
 *   gains 'nodoc' and reports it; the card renders it and stays.
 *
 * Rules (the point of the module):
 *  - On load: sessionStorage['fleet_token'] present => validate ONCE with
 *    GET FLEET_AUTH_PROBE + bearer. 200 => 'ok', fire callbacks. 401 => CLEAR the
 *    stored token and render the card (a stale/rotated secret must not loop).
 *    Anything else => that outcome's word, render the card, and never collapse a
 *    missing door into 'down' (rule 2 + the nodoc split).
 *  - Absent => render the card, issue no requests at all (rule 3).
 *  - Submit => validate with the probe. 200 => store, remove card, fire callbacks.
 *    401 => word 'auth', clear the field, store nothing. Transport failure =>
 *    'down' (unreachable is not "wrong token") (rule 4).
 *  - ?token= is consumed, stripped, and VALIDATED LIKE A SUBMISSION — never trusted
 *    into sessionStorage unvalidated (rule 5; the old bootToken trust path is gone).
 *    401 => fall back to the card.
 *  - Per-origin is intended: sessionStorage is per-origin, so :9120 and :9122 each
 *    unlock with their own token; nothing here shares (rule 6).
 *
 * Token law (load-bearing): never into the URL after boot (consumed + stripped via
 * replaceState), never rendered into the DOM (the password field is the entry
 * mechanism and the ONLY place its value ever sits — never a placeholder, never a
 * title, never echoed), never into localStorage, never into a ring row or a log
 * line. The state word shows a FACT, never the secret. No "remember me":
 * sessionStorage already defines the session, and a persistent token on this box
 * is a decision that has not been made.
 *
 * Mount: this module owns its own card (body-first child, or the element named by
 * window.FLEET_AUTH_MOUNT if a page provides one) — it assumes NO board DOM, NO
 * board ids, NO container id, so the studio pages wire it as-is without forking.
 */
"use strict";
(function () {
  if (window.fleetAuth) return; // one module per page: a second load is a no-op

  var TOKEN_KEY = "fleet_token";
  var PROBE =
    typeof window.FLEET_AUTH_PROBE === "string" && window.FLEET_AUTH_PROBE
      ? window.FLEET_AUTH_PROBE
      : "/api/board";
  var PROBE_MS = 4000; // the board's own poll bound (web/common.js:1443, UI.pollMs = 4000), not a new tunable

  // 'locked' | 'unlocking' | 'ok' | 'auth' | 'down' | 'nodoc' — status() folds
  // 'unlocking' into 'locked': while a probe is in flight and nothing has been
  // validated, "locked" is the honest enum word.
  var state = "locked";
  var token = "";
  var queue = [];
  var gen = 0; // bumped by relock(): a probe outcome from before it is stale
  var card = null,
    field = null,
    word = null;

  function readStored() {
    try {
      if (typeof sessionStorage !== "undefined")
        return String(sessionStorage.getItem(TOKEN_KEY) || "");
    } catch (err) {
      /* no storage: locked, unvalidated */
    }
    return "";
  }

  function storeStored(t) {
    try {
      if (typeof sessionStorage !== "undefined")
        sessionStorage.setItem(TOKEN_KEY, t);
    } catch (err) {
      /* a session without storage still runs this visit */
    }
  }

  function clearStored() {
    try {
      if (typeof sessionStorage !== "undefined")
        sessionStorage.removeItem(TOKEN_KEY);
    } catch (err) {
      /* nothing to clear */
    }
  }

  // ?token= boot path (kept for the witness/tunnel flow, rule 5): consume from the
  // URL, strip it there (same replaceState mechanics the old bootToken used), and
  // hand the token to VALIDATION — never straight into storage.
  function urlToken() {
    var t = "";
    try {
      var loc = window.location;
      if (loc && loc.search && typeof URLSearchParams !== "undefined") {
        var q = new URLSearchParams(loc.search);
        t = String(q.get("token") || "");
        if (t) {
          q.delete("token");
          if (typeof history !== "undefined" && history.replaceState) {
            history.replaceState(
              null,
              "",
              loc.pathname +
                (q.toString() ? "?" + q.toString() : "") +
                (loc.hash || ""),
            );
          }
        }
      }
    } catch (err) {
      /* no URL access: stay locked */
    }
    return t;
  }

  function readField() {
    try {
      return field ? String(field.value || "").replace(/^\s+|\s+$/g, "") : "";
    } catch (err) {
      return "";
    }
  }

  // The field never keeps a secret — not on success, not on refusal.
  function clearField() {
    try {
      if (field) field.value = "";
    } catch (err) {
      /* no field */
    }
  }

  // The state words: facts, never the secret. 'nodoc' says "no door here" — the
  // name-the-missing-door law in three words, not the door's own body prose.
  // 'locked' is the operator-state answer a locked press gets (ruling b). Kept
  // apart in wording from the machine-fault words (auth/down/nodoc): for down/nodoc
  // the door is unreachable or absent, so "unlock first" there would be false.
  var WORD = {
    auth: "auth",
    down: "down",
    nodoc: "no door here",
    locked: "locked — unlock first",
  };

  function setWord(st) {
    try {
      if (!word) return;
      var t = WORD[st] || "";
      word.textContent = t;
      word.className = "stt authstate" + (st ? " " + st : "");
    } catch (err) {
      /* no DOM */
    }
  }

  // Ruling (b): the card's state line is the page-state surface. A press while not
  // ok is answered there in the state's OWN word — 'locked' gives the operator-state
  // answer; auth/down/nodoc keep their machine-fault words (a down/absent door can't
  // be "unlocked first"). Shown first so the answer lands where the operator looks.
  function sayLocked() {
    showCard();
    setWord(state === "unlocking" ? "locked" : state);
  }

  // The ONE real call: GET the page's probe with the bearer. The outcome is an
  // HTTP fact whenever a server answered: 200 'ok', 401 'auth', 404/405/501
  // 'nodoc', anything else 'down'. Only a thrown fetch (no answer at all, no
  // status to read) is 'down' by transport — never a guessed status (rule 4).
  function probe(t, cb) {
    var ctl = null,
      timer = null;
    try {
      ctl = new AbortController();
      timer = setTimeout(function () {
        ctl.abort();
      }, PROBE_MS);
    } catch (err) {
      ctl = null;
    }
    var opts = { cache: "no-store", headers: { Authorization: "Bearer " + t } };
    if (ctl) opts.signal = ctl.signal;
    try {
      fetch(PROBE, opts).then(
        function (r) {
          if (timer) {
            clearTimeout(timer);
            timer = null;
          }
          cb(
            r.ok
              ? "ok"
              : r.status === 401
                ? "auth"
                : r.status === 404 || r.status === 405 || r.status === 501
                  ? "nodoc"
                  : "down",
          );
        },
        function () {
          if (timer) {
            clearTimeout(timer);
            timer = null;
          }
          cb("down");
        },
      );
    } catch (err) {
      if (timer) {
        clearTimeout(timer);
        timer = null;
      }
      cb("down");
    }
  }

  function runCb(cb) {
    try {
      cb();
    } catch (err) {
      /* one listener must not break the rest */
    }
  }

  function schedule(cb) {
    if (typeof queueMicrotask === "function")
      queueMicrotask(function () {
        runCb(cb);
      });
    else
      setTimeout(function () {
        runCb(cb);
      }, 0);
  }

  function flush() {
    var q = queue.slice();
    queue = [];
    for (var i = 0; i < q.length; i++) schedule(q[i]);
  }

  function hideCard() {
    try {
      if (card) card.hidden = true;
    } catch (err) {
      /* no DOM */
    }
  }

  function showCard() {
    if (!card) {
      buildCard();
      return;
    }
    try {
      card.hidden = false;
    } catch (err) {
      /* no DOM */
    }
  }

  // The card carries its own sheet, scoped to its own id: the module owns the card
  // (the header above says so), and pages that do not load the board stylesheet —
  // the studio page keeps its own inline tokens — must not fall back to the
  // browser's white well. var() with literal fallbacks lets each page's palette
  // through when it defines one, and stands on the board's own darks when it does not.
  function ensureCardCss() {
    try {
      if (document.getElementById("fleet-auth-css")) return;
      var st = document.createElement("style");
      st.id = "fleet-auth-css";
      st.textContent =
        "#fleet-auth{display:flex;align-items:center;flex-wrap:wrap;gap:10px;padding:12px 14px;" +
        "background:var(--top,#101318);border-bottom:1px solid var(--line,#232a33);}" +
        "#fleet-auth[hidden]{display:none;}" +
        "#fleet-auth .authlb{font-family:var(--mono,monospace);font-size:10px;letter-spacing:0.05em;" +
        "color:var(--dim,#8b949e);}" +
        "#fleet-auth input{flex:1;min-width:0;background:var(--well,#101318);" +
        "border:1px solid var(--line,#232a33);border-radius:4px;color:var(--tx,#c9d1d9);" +
        "font-family:var(--mono,monospace);font-size:11px;padding:6px 8px;}" +
        "#fleet-auth input:focus{border-color:var(--cyan,#39c5cf);outline:none;}" +
        "#fleet-auth button{background:var(--top,#161b22);border:1px solid var(--line,#30363d);" +
        "color:var(--tx,#c9d1d9);border-radius:6px;padding:5px 10px;" +
        "font-family:var(--mono,monospace);font-size:11px;cursor:pointer;}" +
        "#fleet-auth .authstate:empty{display:none;}" +
        "#fleet-auth .authstate.auth{color:var(--amber,#d29922);}" +
        "#fleet-auth .authstate.down{color:var(--red,#f85149);}" +
        "#fleet-auth .authstate.nodoc{color:var(--amber,#d29922);}";
      (document.head || document.documentElement).appendChild(st);
    } catch (err) {
      /* no DOM or head: the card still mounts, plain */
    }
  }

  // The card: label Token (one word), one password field, one Unlock button, one
  // state word. No prose, no help text, no footer — the constraint is chosen.
  // Enter submits via the form; a paste lands in the field and submits on Enter
  // with nothing intercepted; nothing is auto-typed or defaulted (an empty submit
  // makes no call and prints no word).
  function buildCard() {
    if (card) return;
    ensureCardCss();
    try {
      var mount = null;
      if (window.FLEET_AUTH_MOUNT)
        mount = document.getElementById(window.FLEET_AUTH_MOUNT);
      card = document.createElement("form");
      card.id = "fleet-auth";
      card.className = "card authcard";
      card.setAttribute("novalidate", "novalidate");
      card.innerHTML =
        '<label class="authlb" for="fleet-auth-field">Token</label>' +
        '<input id="fleet-auth-field" type="password" autocomplete="off" spellcheck="false">' +
        '<button type="submit">Unlock</button>' +
        '<span class="stt authstate" id="fleet-auth-word"></span>';
      // Connected-tree lookups are valid only on a connected tree; scope lookups to their container (card is inserted below).
      field = card.querySelector("#fleet-auth-field");
      word = card.querySelector("#fleet-auth-word");
      if (mount && mount.parentNode) mount.parentNode.insertBefore(card, mount);
      else document.body.insertBefore(card, document.body.firstChild);
      card.addEventListener("submit", function (e) {
        if (e && e.preventDefault) e.preventDefault();
        submit();
      });
      card.hidden = false;
    } catch (err) {
      /* no DOM: the page stays locked and silent — no calls, no card */
    }
  }

  function submit() {
    if (state === "ok" || state === "unlocking") return; // one probe in flight; repeat Enter ignored
    var t = readField();
    if (!t) return; // nothing typed: no call, no word
    state = "unlocking";
    setWord("");
    var g = gen;
    probe(t, function (outcome) {
      if (g !== gen) return; // a relock happened mid-probe: this outcome is stale
      if (outcome === "ok") {
        token = t;
        storeStored(t);
        clearField();
        hideCard();
        state = "ok";
        flush();
        return;
      }
      clearField(); // the field never keeps a rejected secret
      state = outcome; // 'auth' | 'down' | 'nodoc' — the fact, unmerged
      setWord(outcome);
    });
  }

  // The relock path (contract, above): a page whose own fetch got a 401 calls this
  // so the dead secret is cleared, the card returns, and status() stops claiming
  // 'ok'. Pages that do NOT call it keep a status() the module cannot see through —
  // the limit is in the header, not hidden.
  function relock() {
    gen++; // any probe in flight is stale on arrival
    clearStored();
    token = "";
    clearField();
    state = "auth"; // the held secret is rejected; the word is the fact
    showCard();
    setWord("auth");
    // queue is NOT flushed: ready() stays parked until a new validation passes.
  }

  function init() {
    var cand = urlToken(); // rule 5: consume + strip; validation decides storage
    var fromUrl = cand !== "";
    if (!cand) cand = readStored();
    if (!cand) {
      state = "locked"; // rule 3: card, zero requests
      buildCard();
      return;
    }
    state = "unlocking";
    var g = gen;
    probe(cand, function (outcome) {
      if (g !== gen) return; // relocked mid-probe: stale
      if (outcome === "ok") {
        token = cand;
        storeStored(cand);
        state = "ok";
        flush();
        return;
      }
      // rule 2: a STORED secret that is rejected is cleared (a stale/rotated token
      // must not loop); rule 5: a rejected URL token falls back to the card WITHOUT
      // touching a stored one this session never judged.
      if (outcome === "auth" && !fromUrl) clearStored();
      state = outcome; // 'auth' | 'down' | 'nodoc' — never merged
      buildCard(); // the card is the fallback in every failure class
      setWord(outcome);
    });
  }

  // ready() contract — CORRECTED, and the correction is recorded because the first
  // version of this comment taught a pattern that does not exist (studio2's
  // byte-audit caught it): flush() EMPTIES the queue (it copies, reassigns to [],
  // then fires), so a callback fires AT MOST ONCE per registration — nothing
  // re-adds it after it fires. One truth, two sides: (a) a callback still PARKED
  // when a relock arrives survives it (relock() deliberately does not flush) and
  // fires on the next success — no re-registration needed, because it has not
  // fired yet; (b) a callback that has ALREADY fired is GONE, so a page that
  // wants to repaint after a mid-session 401 must re-register ready(cb) once per
  // lock cycle, with a page flag against duplicates within a cycle. Either way
  // the page's boot must be IDEMPOTENT, because (b)'s duplicates all fire
  // together. The pattern is live in web/studio.html: it calls fleetAuth.relock()
  // on its own 401 (web/studio.html:1538, and again at 1571) and keeps a booted
  // flag, so a callback that fires again after a relock is guarded, not doubled
  // (web/studio.html:5002).
  window.fleetAuth = {
    ready: function (cb) {
      if (typeof cb !== "function") return;
      if (state === "ok")
        schedule(cb); // already unlocked: scheduled, never polling
      else queue.push(cb); // locked/unlocking/auth/down/nodoc: fire on the next success
    },
    token: function () {
      return state === "ok" ? token : null; // the page's ONLY read path; null until validated
    },
    status: function () {
      return state === "unlocking" ? "locked" : state;
    },
    relock: relock,
    sayLocked: sayLocked,
  };

  init();
})();
