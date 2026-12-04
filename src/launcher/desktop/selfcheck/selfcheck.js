/** Exercises the embedded page without joining a player's session. */
(() => {
  if (window.__GDL_SELFCHECK_STARTED__) return;
  window.__GDL_SELFCHECK_STARTED__ = true;
  window.__GDL_CHECK__ = true;

  const READY_WAIT = 10_000;
  const STATE_WAIT = 2_000;
  const FONT_WAIT = 2_000;
  const CSP_WAIT = 2_000;
  const FONT_SIZE = 64;
  const MAX_DIAGNOSTICS = 32;
  const MAX_DETAIL_LENGTH = 2_048;
  // A broken policy must still never send this deliberate refusal probe to the internet.
  const CSP_PROBE_URL = "http://127.0.0.1:9/";
  const started = performance.now();
  const checks = [];
  const scriptErrors = [];
  const promiseErrors = [];
  const consoleErrors = [];
  const cspErrors = [];
  const originalConsoleError = console.error.bind(console);
  let expectedCsp = null;

  function describe(value) {
    try {
      const text = value instanceof Error ? value.stack || value.message
        : typeof value === "string" ? value : JSON.stringify(value) ?? String(value);
      return text.slice(0, MAX_DETAIL_LENGTH);
    } catch { return "An error value could not be described"; }
  }

  function remember(list, value) {
    if (list.length < MAX_DIAGNOSTICS) list.push(describe(value));
  }

  function record(id, passed, detail = "") {
    checks.push({ id, passed, detail: describe(detail) });
  }

  window.addEventListener("error", event => {
    remember(scriptErrors, event.error ?? `${event.message} (${event.filename}:${event.lineno})`);
  });
  window.addEventListener("unhandledrejection", event => remember(promiseErrors, event.reason));
  console.error = (...values) => {
    remember(consoleErrors, values.map(describe).join(" "));
    originalConsoleError(...values);
  };
  window.addEventListener("securitypolicyviolation", event => {
    if (expectedCsp && event.effectiveDirective === "img-src" && event.disposition === "enforce"
        && (event.blockedURI === CSP_PROBE_URL || event.blockedURI === new URL(CSP_PROBE_URL).origin)) {
      expectedCsp();
      return;
    }
    remember(cspErrors, `${event.effectiveDirective}: ${event.blockedURI} (${event.disposition})`);
  });

  async function bounded(task, wait, detail) {
    let timer;
    try {
      return await Promise.race([
        Promise.resolve().then(task),
        new Promise((_, reject) => { timer = setTimeout(() => reject(new Error(detail)), wait); }),
      ]);
    } finally { clearTimeout(timer); }
  }

  async function test(id, task) {
    try {
      const detail = await task();
      record(id, true, detail ?? "");
      return true;
    } catch (error) {
      record(id, false, error);
      return false;
    }
  }

  function require(condition, detail) {
    if (!condition) throw new Error(detail);
  }

  async function ready() {
    let listener;
    try {
      await bounded(() => new Promise(resolve => {
        listener = resolve;
        window.addEventListener("gdl:ready", listener, { once: true });
      }), READY_WAIT, "The page did not become ready");
    } finally { if (listener) window.removeEventListener("gdl:ready", listener); }
    require(typeof window.gdlCheck?.show === "function", "The page check interface is unavailable");
  }

  async function show(state) {
    await bounded(() => window.gdlCheck.show(state), STATE_WAIT, `State ${state.id} did not finish rendering`);
    const missing = window.gdlCheck.missingStrings();
    require(Array.isArray(missing), "The page did not return its missing wording keys");
    record(`state.${state.id}.strings`, missing.length === 0, missing.join(", "));
    const headings = document.querySelectorAll("h1").length;
    record(`state.${state.id}.heading`, headings === 1, `${headings} h1 elements`);
  }

  async function fonts() {
    const samples = window.gdlCheck.fontSamples;
    require(samples && Object.keys(samples).length > 0, "The page did not provide font samples");
    const canvas = document.createElement("canvas");
    const context = canvas.getContext("2d");
    require(context, "Canvas text measurement is unavailable");
    for (const [family, sample] of Object.entries(samples)) {
      await test(`font.${family}`, async () => {
        const faces = await bounded(() => document.fonts.load(`${FONT_SIZE}px "${family}"`, sample),
          FONT_WAIT, `Font ${family} did not finish loading`);
        const matching = faces.filter(face => face.family.replace(/^["']|["']$/g, "") === family);
        require(matching.length > 0 && matching.every(face => face.status === "loaded"),
          `Font ${family} has no loaded face`);
        // A successful FontFaceSet query alone can still be satisfied by fallback glyphs.
        const widths = ["monospace", "serif"].map(fallback => {
          context.font = `${FONT_SIZE}px ${fallback}`;
          const fallbackWidth = context.measureText(sample).width;
          context.font = `${FONT_SIZE}px "${family}", ${fallback}`;
          return { fallback, fallbackWidth, width: context.measureText(sample).width };
        });
        require(widths.some(value => value.width !== value.fallbackWidth),
          `Font ${family} measures exactly like both fallbacks`);
        return JSON.stringify({ sample, widths });
      });
    }
  }

  async function csp() {
    const probe = document.createElement("img");
    let loaded = false;
    probe.addEventListener("load", () => { loaded = true; });
    try {
      await bounded(() => new Promise(resolve => {
        expectedCsp = resolve;
        probe.src = CSP_PROBE_URL;
        document.body.append(probe);
      }), CSP_WAIT, "The forbidden image did not produce an enforced img-src violation");
      require(!loaded, "The forbidden image loaded");
      return "The image was refused by the enforced img-src policy";
    } finally {
      expectedCsp = null;
      probe.remove();
    }
  }

  function media() {
    const matches = query => window.matchMedia(query).matches;
    return {
      forcedColors: matches("(forced-colors: active)"),
      prefersContrast: ["more", "less", "custom"].find(value => matches(`(prefers-contrast: ${value})`)) ?? "no-preference",
      reducedMotion: matches("(prefers-reduced-motion: reduce)"),
      colorScheme: matches("(prefers-color-scheme: dark)") ? "dark"
        : matches("(prefers-color-scheme: light)") ? "light" : "no-preference",
    };
  }

  function finish() {
    record("noScriptError", scriptErrors.length === 0, scriptErrors.join("\n"));
    record("noUnhandledRejection", promiseErrors.length === 0, promiseErrors.join("\n"));
    record("noConsoleError", consoleErrors.length === 0, consoleErrors.join("\n"));
    record("noCspViolation", cspErrors.length === 0, cspErrors.join("\n"));
    return { checks, origin: location.origin, media: media(), elapsedMs: performance.now() - started };
  }

  async function run() {
    const preview = window.__GDL_PREVIEW__;
    const seconds = window.__GDL_MEASURE__;
    const measuring = Number.isFinite(seconds) && seconds > 0;
    let measure;
    try {
      await ready();
      record("ready", true);
      const states = await bounded(() => window.__TAURI__.core.invoke("selfcheck_states"),
        STATE_WAIT, "The native page states did not arrive");
      require(Array.isArray(states) && states.length > 0, "No page states were returned");
      if (typeof preview === "string") {
        const state = states.find(value => value.id === preview);
        require(state, `Unknown preview state ${preview}`);
        await show(state);
        if (!measuring) return;
        await test("measure", async () => {
          require(typeof window.gdlCheck.measure === "function", "The page measurement hook is unavailable");
          measure = [await window.gdlCheck.measure(seconds)];
        });
      } else {
        for (const state of states) await test(`state.${state.id}.render`, () => show(state));
        await fonts();
        await test("cspEnforced", csp);
        require(typeof window.gdlPageTests === "function", "The page test suite is unavailable");
        const pageChecks = await window.gdlPageTests();
        require(Array.isArray(pageChecks) && pageChecks.length > 0, "The page test suite returned no checks");
        checks.push(...pageChecks);
      }
    } catch (error) {
      record("selfcheck", false, error);
      if (typeof preview === "string" && !measuring) {
        console.error(error);
        return;
      }
    }
    // Deliver queued promise and policy events before taking the final error counts.
    await new Promise(resolve => setTimeout(resolve, 0));
    const report = finish();
    if (measure) report.measure = measure;
    await window.__TAURI__.core.invoke("selfcheck_report", { report });
  }

  void run().catch(error => originalConsoleError("The window check could not report its result", error));
})();
