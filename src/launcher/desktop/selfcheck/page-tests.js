/** Runs the page's own checks inside its hidden web view. */
(() => {
  /** A failing asynchronous check cannot hold up the rest of the report. */
  const PAGE_TEST_WAIT = 2_000;

  /** Additional groups register here before the self-check asks for its report. */
  window.gdlPageTestGroups = [];

  function assert(condition, detail) {
    if (!condition) throw new Error(detail);
  }

  function equal(actual, expected) {
    assert(JSON.stringify(actual) === JSON.stringify(expected),
      `Expected ${JSON.stringify(expected)}, got ${JSON.stringify(actual)}`);
  }

  async function rejects(task) {
    let refused = false;
    try {
      await task();
    } catch {
      refused = true;
    }
    assert(refused, "The invalid input was accepted");
  }

  /** Returns checks with an individual deadline and a useful failure detail. */
  window.gdlPageTests = async () => {
    const [format, strings, dom] = await Promise.all([
      import(new URL("js/format.js", location.href)),
      import(new URL("js/strings.js", location.href)),
      import(new URL("js/dom.js", location.href)),
    ]);
    const checks = [];
    async function test(id, task) {
      let timer;
      try {
        await Promise.race([
          Promise.resolve().then(task),
          new Promise((_, reject) => {
            timer = setTimeout(() => reject(new Error("The page check timed out")), PAGE_TEST_WAIT);
          }),
        ]);
        checks.push({ id, passed: true, detail: "" });
      } catch (error) {
        checks.push({ id, passed: false, detail: String(error) });
      } finally {
        clearTimeout(timer);
      }
    }
    const context = { test, assert, equal, rejects, format, strings, dom };
    for (const group of window.gdlPageTestGroups) await group(context);
    return checks;
  };

  window.gdlPageTestGroups.push(async ({ test, equal, assert, format, dom }) => {
    const sizeText = (n, platform) => dom.say(dom.el("span"), "page.w2.space.needs", {
      needed: dom.A.bytes(n, platform),
    }).textContent;

    await test("format.bytes_on_windows_are_units_of_1024_named_kb_mb_gb", () => {
      const size = format.bytes(1_460_000_000, "windows-x64");
      equal([size.number, size.key], ["1.36", "unit.gb"]);
      equal(sizeText(1_460_000_000, "windows-x64"), "Needs 1.36 GB");
      equal(sizeText(39_845_888, "windows-x64"), "Needs 38 MB");
      equal(sizeText(1024, "windows-x64"), "Needs 1 KB");
    });
    await test("format.bytes_on_linux_are_units_of_1000", () => {
      equal(sizeText(1_460_000_000, "linux-x64"), "Needs 1.46 GB");
      equal(sizeText(39_845_888, "linux-x64"), "Needs 39.8 MB");
      equal(sizeText(1000, null), "Needs 1 KB");
    });
    await test("format.under_a_kilobyte_is_bytes_with_its_plural", () => {
      equal(sizeText(0, null), "Needs 0 bytes");
      equal(sizeText(1, null), "Needs 1 byte");
      equal(sizeText(2, null), "Needs 2 bytes");
      equal(sizeText(1023, "windows-x64"), "Needs 1,020 bytes");
    });
    await test("format.a_date_is_day_month_year", () => {
      equal(format.date("2026-12-01T12:00:00Z"), "1 December 2026");
    });
    await test("format.a_clock_time_is_two_digits_each", () => {
      equal(format.clock(new Date(2026, 11, 1, 4, 5)), "04:05");
      equal(format.clock(new Date(2026, 11, 1, 0, 0)), "00:00");
    });
    await test("format.a_duration_rounds_up_to_its_unit", () => {
      equal(format.duration(0), { key: "time.seconds", n: 0 });
      equal(format.duration(0.1), { key: "time.seconds", n: 1 });
      equal(format.duration(59.1), { key: "time.seconds", n: 60 });
      equal(format.duration(60), { key: "time.minutes", n: 1 });
      equal(format.duration(61), { key: "time.minutes", n: 2 });
      equal(format.duration(3600), { key: "time.hours", n: 1 });
      equal(format.duration(3601), { key: "time.hours", n: 2 });
    });
    await test("format.the_middle_of_a_long_name_is_cut_keeping_both_ends", () => {
      const name = "abcdefghijklmnopqrstuvwxyz0123456789ABCDEFGHIJKLMNOPQRSTUVWXYZ";
      const shown = format.middle(name, 56);
      equal(shown, name.slice(0, 24) + "..." + name.slice(-29));
      equal(shown.length, 56);
      equal(format.middle(name, 40), name.slice(0, 24) + "..." + name.slice(-13));
      equal(format.middle("short", 56), "short");
      const unicode = "😀".repeat(60);
      const shortened = format.middle(unicode, 56);
      equal(Array.from(shortened).length, 56);
      assert(shortened.startsWith("😀") && shortened.endsWith("😀"), "A surrogate pair was split");
    });
    await test("format.a_list_is_joined_with_and", () => {
      equal(format.list([]), "");
      equal(format.list(["one"]), "one");
      equal(format.list(["one", "two"]), "one and two");
      equal(format.list(["one", "two", "three"]), "one, two and three");
    });
    await test("format.a_count_and_a_percentage_keep_their_numeric_rules", () => {
      equal(format.count(12345), "12,345");
      equal(format.percent(1, 3), 33);
      equal(format.percent(10, 0), 0);
      equal(format.percent(10, 5), 100);
    });
  });

  window.gdlPageTestGroups.push(async ({ test, equal, assert, rejects, strings, dom }) => {
    await test("strings.a_rule_key_wins_over_its_code_key", () => {
      equal(strings.pick("error.folder.collision.present.title", "error.folder.collision.title"),
        "Something already stands where the launcher was about to put a file.");
    });
    await test("strings.a_phase_falls_back_to_the_shared_key", () => {
      strings.resetMissing();
      equal(strings.pick("phase.update.checkInstalled", "phase.checkInstalled"), "Checking your game");
      equal(strings.missingKeys(), []);
    });
    await test("strings.a_plural_is_chosen_by_n", () => {
      equal(dom.say(dom.el("span"), "unit.bytes", { n: dom.A.count(1) }).textContent, "1 byte");
      equal(dom.say(dom.el("span"), "unit.bytes", { n: dom.A.count(2) }).textContent, "2 bytes");
      equal(dom.say(dom.el("span"), "unit.bytes", { n: 0 }).textContent, "0 bytes");
    });
    await test("strings.a_missing_key_is_recorded_and_draws_nothing", () => {
      strings.resetMissing();
      const target = dom.el("span", {}, "old");
      dom.say(target, "test.absent");
      equal(target.textContent, "");
      equal(strings.missingKeys(), ["test.absent"]);
      strings.resetMissing();
    });
    await test("strings.a_placeholder_takes_its_typed_argument", () => {
      const target = dom.say(dom.el("span"), "page.w2.space.needs", {
        needed: dom.A.bytes(39_845_888, "windows-x64"),
      });
      equal(target.textContent, "Needs 38 MB");
      equal(target.querySelector(".gdl-keep").textContent, "38 MB");
      equal(target.querySelector(".gdl-figs").textContent, "38");
      dom.say(target, "page.w14.folder", { folder: dom.A.path("C:\\Games\\GDL") });
      equal(target.textContent, "Folder: C:\\Games\\GDL");
      equal(target.querySelector(".gdl-path").textContent, "C:\\Games\\GDL");
      dom.say(target, "page.w17.runsOn", { platform: dom.A.value("platform", "linux-x64") });
      equal(target.textContent, "On Linux");
      assert(Object.isFrozen(dom.A.path("a")) && Object.isFrozen(dom.A.list(["a"])),
        "A typed argument remained mutable");
    });
    await test("strings.the_table_is_refused_unless_it_is_json", async () => {
      const before = strings.pick("window.title");
      await rejects(() => strings.load(async () => new Response("<html></html>", {
        headers: { "Content-Type": "text/html" },
      })));
      equal(strings.pick("window.title"), before);
    });
    await test("strings.malformed_table_shapes_leave_the_good_table_intact", async () => {
      const before = strings.pick("window.title");
      for (const table of [null, [], {}, { meta: {}, strings: {} }, {
        meta: { language: "en-GB", name: "English", direction: "ltr", draft: true, held: [] },
        strings: { "test.plural": { one: "{n}" } },
      }]) {
        await rejects(() => strings.load(async () => new Response(JSON.stringify(table), {
          headers: { "Content-Type": "application/json; charset=utf-8" },
        })));
      }
      equal(strings.pick("window.title"), before);
    });
    await test("strings.only_displayed_fallback_words_are_marked_as_used", () => {
      strings.resetUsed();
      strings.pick("phase.update.checkInstalled", "phase.checkInstalled");
      equal(strings.usedKeys(), ["phase.checkInstalled"]);
      strings.resetUsed();
    });
  });

  window.gdlPageTestGroups.push(async ({ test, equal, assert, rejects, dom }) => {
    await test("dom.a_number_is_set_whole_in_the_figures_face", () => {
      const target = dom.setText(dom.el("p"), "Needs 1.4 GB");
      equal(target.querySelectorAll(".gdl-figs").length, 1);
      equal(target.querySelector(".gdl-figs").textContent, "1.4");
      equal(target.querySelector(".gdl-keep").textContent, "1.4 GB");
    });
    await test("dom.a_sentences_own_point_stays_the_hands", () => {
      const target = dom.setText(dom.el("p"), "version 1.0.1.");
      const figures = target.querySelector(".gdl-figs");
      equal(figures.textContent, "1.0.1");
      equal(figures.nextSibling.nodeType, Node.TEXT_NODE);
      equal(figures.nextSibling.textContent, ".");
      equal(target.textContent, "version 1.0.1.");
    });
    await test("dom.a_path_breaks_only_after_separators_and_keeps_every_character", () => {
      for (const path of ["C:\\Program Files\\GDL 1.0\\", "/home/Player/Game 1.0", "\\\\server\\share\\GDL", "name"] ) {
        const target = dom.pathSpan(path);
        equal(target.textContent, path);
        equal(target.querySelectorAll("wbr").length, (path.match(/[\\/]/g) ?? []).length);
        for (const boundary of target.querySelectorAll("wbr")) {
          assert(/[\\/]$/.test(boundary.previousSibling.textContent), "A path broke inside its name");
        }
      }
    });
    await test("dom.words_are_never_parsed_as_markup", () => {
      const target = dom.setText(dom.el("p"), "<b>x</b>");
      equal(target.childNodes.length, 1);
      equal(target.firstChild.nodeType, Node.TEXT_NODE);
      equal(target.textContent, "<b>x</b>");
      equal(target.querySelector("b"), null);
    });
    await test("dom.active_attributes_and_elements_are_refused", async () => {
      for (const name of ["style", "href", "target", "onclick", "onClick", "src", "srcdoc"]) {
        await rejects(() => dom.el("span", { [name]: "ignored" }));
      }
      await rejects(() => dom.el("script"));
      await rejects(() => dom.svg("foreignObject"));
      const mark = dom.svg("svg", { viewBox: "0 0 20 20", "aria-hidden": "true" }, [
        dom.svg("path", { d: "M0 0L20 20", fill: "currentColor" }),
      ]);
      equal(mark.namespaceURI, "http://www.w3.org/2000/svg");
    });
  });
})();

window.gdlPageTestGroups.push(async ({ test, equal, assert, strings, dom }) => {
  const [store, router, ipc, main, art] = await Promise.all([
    import(new URL("js/store.js", location.href)),
    import(new URL("js/router.js", location.href)),
    import(new URL("js/ipc.js", location.href)),
    import(new URL("js/main.js", location.href)),
    import(new URL("js/art.js", location.href)),
  ]);
  const states = await ipc.call("selfcheck_states");
  const base = states.find(view => view.id === "w1");
  const copy = value => JSON.parse(JSON.stringify(value));
  const tick = () => Promise.resolve();
  const root = () => document.getElementById("gdl-root");

  for (const view of states) {
    await test(`render.${view.id}.a_same_view_does_not_rerender`, async () => {
      await window.gdlCheck.show(view);
      const heading = root().querySelector("h1");
      store.set(copy(store.state));
      await tick();
      assert(heading === root().querySelector("h1"), "An equal view replaced its heading");
    });
  }

  function fixture({ hiddenHeading = false, missing = false, held = false } = {}) {
    return router.register("render-test", {
      reads: state => [state.folder, state.ui.detailsOpen],
      render: () => {
        const heading = dom.say(dom.el("h1", { class: hiddenHeading ? "gdl-sr" : "gdl-floor" }), "page.w14.name");
        const tech = dom.el("pre", { class: "gdl-tech gdl-floor", "data-focus": "technical", tabindex: "0" }, "synthetic diagnostic");
        // Hidden engines have no scroll range; exercise restoration with an owned property.
        Object.defineProperty(tech, "scrollTop", { writable: true, value: 0 });
        const body = dom.el("section", {}, [heading, tech]);
        if (missing) body.append(dom.say(dom.el("p"), "test.absent"));
        if (held) body.append(dom.say(dom.el("p"), "card.reach"));
        return { id: "render-test", name: "page.w14.name", head: "back", sheet: art.SHEET.reading,
          body, focus: tech };
      },
    });
  }

  await test("render.a_rerender_keeps_the_scroll", async () => {
    store.seed(copy(base.session));
    const remove = fixture();
    try {
      router.go("render-test", {}, false, true);
      const scroller = root().querySelector(".gdl-scroller");
      Object.defineProperty(scroller, "scrollTop", { writable: true, value: 37 });
      root().querySelector(".gdl-tech").scrollTop = 19;
      const heading = root().querySelector("h1");
      assert(document.activeElement === heading, "Initial focus missed the heading");
      store.set({ ui: { ...store.state.ui, detailsOpen: true } });
      await tick();
      assert(heading !== root().querySelector("h1"), "The changed view did not render");
      assert(scroller === root().querySelector(".gdl-scroller"), "The shell was replaced");
      equal(scroller.scrollTop, 37);
      equal(root().querySelector(".gdl-tech").scrollTop, 19);
      assert(document.activeElement === root().querySelector("h1"), "Heading focus was lost");
    } finally { remove(); }
  });

  await test("render.a_selection_in_a_technical_block_survives_a_retry", async () => {
    store.seed(copy(base.session));
    const remove = fixture();
    try {
      router.go("render-test", {}, false, true);
      const tech = root().querySelector(".gdl-tech");
      const selection = window.getSelection();
      selection.setBaseAndExtent(tech.firstChild, 2, tech.firstChild, 12);
      const text = selection.toString();
      const folder = copy(store.state.folder);
      folder.retryAfterMs = 100;
      await store.refreshFolder(true, { call: async () => folder });
      await tick();
      assert(root().querySelector(".gdl-tech") === tech, "An unchanged retry replaced the technical block");
      equal(selection.toString(), text);
      store.set({ ui: { ...store.state.ui, detailsOpen: true } });
      await tick();
      assert(root().querySelector(".gdl-tech") === tech, "A changed view replaced selected technical text");
      equal(selection.toString(), text);
    } finally { window.getSelection().removeAllRanges(); remove(); }
  });

  await test("render.a_hidden_heading_uses_the_pages_focus_target", () => {
    const remove = fixture({ hiddenHeading: true });
    try {
      router.go("render-test", {}, false, true);
      assert(document.activeElement === root().querySelector(".gdl-tech"), "A hidden heading took focus");
    } finally { remove(); }
  });

  await test("render.footer_changes_keep_the_pages_nodes", async () => {
    await window.gdlCheck.show(base);
    const heading = root().querySelector("h1");
    root().querySelector('[data-focus="about"]').focus();
    store.set({ session: { ...store.state.session, launcher: { ...store.state.session.launcher, version: "2.0.0" } } });
    await tick();
    assert(heading === root().querySelector("h1"), "A footer change replaced the page");
    assert(root().querySelector("footer").textContent.includes("2.0.0"), "The footer kept its old version");
    equal(document.activeElement.dataset.focus, "about");
  });

  await test("render.repeated_check_states_keep_missing_word_evidence", async () => {
    const remove = fixture({ missing: true });
    try {
      for (let pass = 0; pass < 2; pass += 1) {
        await window.gdlCheck.show({ ...base, page: "render-test" });
        equal(window.gdlCheck.missingStrings(), ["test.absent"]);
      }
    } finally { remove(); strings.resetMissing(); }
  });

  await test("strings.a_held_key_brings_the_stamp", async () => {
    const table = await (await fetch("strings/en.json")).json();
    const remove = fixture({ held: true });
    try {
      await strings.load(async () => new Response(JSON.stringify({ ...table, meta: { ...table.meta, draft: false } }), {
        headers: { "Content-Type": "application/json" },
      }));
      router.go("render-test", {}, false, true);
      equal(root().querySelector(".gdl-draft").textContent, table.strings["common.draft"]);
    } finally { remove(); await strings.load(); }
  });

  await test("render.check_states_only_render_views", async () => {
    const before = ipc.calls().length;
    for (const view of states) {
      await window.gdlCheck.show(view);
      equal(router.current().id, view.page.toLowerCase());
      equal(store.state.folder, view.folder ?? view.session.start);
    }
    equal(ipc.calls().length, before);
  });

  await test("render.audit_refuses_hidden_names_and_hidden_focus", () => {
    const remove = router.register("audit-test", {
      reads: () => [], render: () => {
        const button = dom.el("button", { class: "gdl-item" }, dom.el("span", { "aria-hidden": "true" }, "decoration"));
        const focus = dom.el("button", { hidden: true }, "hidden");
        return { id: "audit-test", name: "page.w14.name", head: "none", sheet: art.SHEET.reading,
          body: dom.el("section", {}, [dom.el("h1", {}, "synthetic"), button, focus]), focus };
      },
    });
    try {
      router.go("audit-test", {}, false, true);
      equal(window.gdlCheck.audit().unnamedItems.length, 1);
      equal(window.gdlCheck.audit().focusable, false);
    } finally { remove(); }
  });

  await test("render.startup_awaits_listeners_and_reconciles_snapshot_events", async () => {
    const listeners = new Map();
    const order = [];
    const session = copy(base.session);
    const bridge = {
      listen: async (name, handler) => {
        await tick(); listeners.set(name, handler); order.push(name);
        return () => listeners.delete(name);
      },
      call: async name => {
        order.push(name);
        if (name === "session_open") {
          equal(listeners.size, 10);
          listeners.get("open-paths")({ paths: ["/synthetic/one.iso"], from: "secondStart" });
          listeners.get("open-paths")({ paths: ["/synthetic/two.iso"], from: "secondStart" });
          listeners.get("newer-launcher")({ path: "/synthetic/launcher", version: "2.0.0" });
          listeners.get("update-status")({ state: "checking" });
          return session;
        }
        equal(name, "ui_ready");
        equal(store.state.session.paths, ["/synthetic/one.iso", "/synthetic/two.iso", "/synthetic/while-loading.iso"]);
        equal(store.state.session.offered.version, "2.0.0");
        equal(store.state.update.state, "checking");
        equal(order.at(-2), "fonts");
        return null;
      },
    };
    const stop = await main.start({ bridge, loadWords: async () => {}, checking: false,
      waitMarble: async () => {
        equal(order.at(-1), "session_open");
        order.push("marble");
        listeners.get("open-paths")({ paths: ["/synthetic/while-loading.iso"], from: "secondStart" });
        await tick();
      },
      waitFonts: async () => { order.push("fonts"); } });
    stop();
    equal(listeners.size, 0);
  });

  await test("render.a_job_finished_before_attach_refreshes_the_snapshot", async () => {
    for (const refusal of [false, true]) {
      let reads = 0;
      const session = copy(base.session);
      const bridge = {
        listen: async () => () => {}, channel: onmessage => ({ onmessage }),
        call: async name => {
          if (name === "session_open") {
            reads += 1;
            return { ...session, job: reads === 1 ? { jobId: "j-1", kind: "install", progress: "job", phases: [], phase: null, held: null } : null };
          }
          if (name === "job_attach") {
            if (refusal) throw { code: "internal", rule: "jobUnknown", args: {}, actions: [] };
            return { attached: false };
          }
          return null;
        },
      };
      const stop = await main.start({ bridge, loadWords: async () => {}, waitFonts: async () => {},
        waitMarble: async () => {}, checking: false });
      equal(reads, 2); equal(store.state.job, null); equal(router.current().id, "w1"); stop();
    }
  });

  await test("render.job_channels_use_their_bound_id_and_finished_stays_finished", () => {
    store.seed(copy(base.session));
    store.jobEvent({ kind: "started", jobId: "j-1", job: "install", progress: "job", phases: [] });
    store.jobEvent({ kind: "phase", id: "stage", cancellable: true, unit: "bytes" }, "j-1");
    equal(store.state.job.phase.id, "stage");
    store.jobEvent({ kind: "progress", done: 3, total: 10, unit: "bytes" }, "old-job");
    equal(store.state.job.progress, null);
    store.event("closing", { jobId: "j-1", cancelled: true });
    equal(store.state.job.closing, true);
    store.jobEvent({ kind: "finished", outcome: "succeeded", changes: "committed" }, "j-1");
    store.event("closing", { jobId: "j-1", cancelled: false });
    equal(store.state.job.closing, false);
  });

  await test("render.an_immediate_game_exit_wins_in_either_order", () => {
    const running = { state: "running", folder: "/synthetic/game", pid: 123, startedAt: "2026-12-01T10:00:00Z", exit: null };
    const exited = { ...running, state: "exited", exit: { unexpected: true } };
    for (const replies of [[running, exited], [exited, running]]) {
      store.set({ game: null });
      for (const reply of replies) store.gameReply(reply);
      equal(store.state.game, exited);
    }
    store.gameReply({ ...running, pid: 124 });
    equal(store.state.game.pid, 124);
  });

  await test("render.progress_updates_keep_nodes_without_hiding_other_view_changes", async () => {
    store.seed(copy(base.session));
    store.jobEvent({ kind: "started", jobId: "j-1", job: "install", progress: "job", phases: [] });
    let renders = 0;
    let updates = 0;
    const remove = router.register("progress-test", {
      reads: state => [state.job, state.folder],
      render: () => {
        renders += 1;
        const heading = dom.el("h1", {}, "synthetic progress");
        return { id: "progress-test", name: "page.w3.name", head: "none", sheet: art.SHEET.reading, body: heading, focus: heading };
      },
      update: event => { updates += 1; return event.kind === "progress"; },
    });
    try {
      router.go("progress-test", {}, false, true);
      const heading = root().querySelector("h1");
      store.jobEvent({ kind: "progress", done: 1, total: 10, unit: "bytes" }, "j-1");
      await tick();
      equal(updates, 1); equal(renders, 1);
      assert(root().querySelector("h1") === heading, "Progress replaced the heading");
      store.set({ folder: { ...store.state.folder, mode: "launch" } });
      store.jobEvent({ kind: "progress", done: 2, total: 10, unit: "bytes" }, "j-1");
      await tick();
      equal(renders, 2);
      store.jobEvent({ kind: "finished", outcome: "cancelled", changes: "none" }, "j-1");
      store.jobEvent({ kind: "started", jobId: "j-2", job: "install", progress: "job", phases: [] }, "j-2");
      equal(store.state.job.jobId, "j-2");
      await tick();
    } finally { remove(); }
  });

  await test("render.font_loading_does_not_require_a_layout_or_success", async () => {
    const samples = [];
    await main.fontsReady({ load: (face, text) => {
      samples.push(text); return Promise.reject(new Error("synthetic font refusal"));
    } });
    equal(samples, ["Gauntlet", "1036", "."]);
  });
  await window.gdlCheck.show(base);
});

window.gdlPageTestGroups.push(async ({ test, equal, assert, dom }) => {
  const [store, ipc, install, art, router] = await Promise.all([
    import(new URL("js/store.js", location.href)),
    import(new URL("js/ipc.js", location.href)),
    import(new URL("js/pages/w2.js", location.href)),
    import(new URL("js/art.js", location.href)),
    import(new URL("js/router.js", location.href)),
  ]);
  const states = await ipc.call("selfcheck_states");
  const welcome = states.find(view => view.id === "w1");
  const empty = states.find(view => view.id === "w2-empty");
  const ready = states.find(view => view.id === "w2-ready");
  const copy = value => JSON.parse(JSON.stringify(value));
  const root = () => document.getElementById("gdl-root");
  const words = (key, args = {}) => dom.say(dom.el("span"), key, args).textContent;
  const settled = () => new Promise(resolve => setTimeout(resolve, 0));
  const source = path => ({ ...copy(ready.source), path });
  const status = path => ({ ...copy(ready.install), path });
  const plan = (destination, planId = "synthetic-plan") => ({ ...copy(ready.installPlan), destination, planId });
  const refusal = detail => ({ code: "internal", rule: "refused", args: {}, actions: ["retry"], detail });
  const button = (key, host = root()) => [...host.querySelectorAll("button")]
    .find(node => node.querySelector(".gdl-label")?.textContent === words(key)
      || node.getAttribute("aria-label") === words(key)
      || node.textContent === words(key));

  function deferred() {
    let resolve;
    let reject;
    const promise = new Promise((yes, no) => { resolve = yes; reject = no; });
    return { promise, resolve, reject };
  }

  /** Isolates each controller's subscriptions and native answers from rendered fixtures. */
  async function controlled(patch, answer, task, options = {}) {
    await window.gdlCheck.show(welcome);
    store.set({ install: { folder: empty.install.path, status: copy(empty.install), source: null,
      plan: null, dragging: false, ...patch }, job: null });
    const calls = [];
    const routes = [];
    const announcements = [];
    const alerts = [];
    const bridge = {
      call: async (name, args = {}) => { calls.push({ name, args }); return answer(name, args); },
      channel: onmessage => ({ onmessage }),
    };
    const { beforeMount, ...controllerOptions } = options;
    const controller = install.createController({ bridge, checking: true,
      navigate: (id, params) => routes.push({ id, params }),
      announce: (...args) => announcements.push(args), alert: (...args) => alerts.push(args), ...controllerOptions });
    beforeMount?.();
    controller.mount();
    try { await task({ controller, calls, routes, announcements, alerts }); }
    finally { controller.dispose(); await window.gdlCheck.show(welcome); }
  }

  /** Uses ordinary router redraws with a synthetic bridge owned by this page visit. */
  async function rendered(answer, task) {
    const calls = [];
    const bridge = {
      call: async (name, args = {}) => { calls.push({ name, args }); return answer(name, args); },
      channel: onmessage => ({ onmessage }),
    };
    const unregister = router.register("w2-test", { ...install,
      render: context => ({ ...install.render({ ...context, bridge, checking: true }), id: "w2-test" }) });
    try {
      await window.gdlCheck.show(empty);
      router.go("w1");
      router.go("w2-test");
      await task(calls);
    }
    finally {
      router.go("w1");
      unregister();
      await window.gdlCheck.show(welcome);
    }
  }

  for (const view of states.filter(view => view.page === "W2")) {
    await test(`install.${view.id}_renders_without_native_work_or_broken_references`, async () => {
      const before = ipc.calls().length;
      await window.gdlCheck.show(view);
      equal(ipc.calls().length, before);
      equal(root().querySelectorAll("h1").length, 1);
      assert(root().querySelectorAll(".is-sel").length <= 1, "Several actions were selected");
      equal(window.gdlCheck.missingStrings(), []);
      for (const node of root().querySelectorAll("[aria-describedby], [aria-controls], [aria-labelledby], [for]")) {
        for (const name of ["aria-describedby", "aria-controls", "aria-labelledby", "for"]) {
          for (const id of (node.getAttribute(name) ?? "").split(/\s+/).filter(Boolean)) {
            assert(document.getElementById(id), `The ${name} reference ${id} is missing`);
          }
        }
      }
      const start = button("page.w2.install");
      assert(start, "Install has no action");
      equal(start.getAttribute("aria-disabled") === "true", !view.installPlan?.ready);
      equal(start.disabled, false);
      assert(start.tabIndex >= 0, "Waiting Install cannot receive keyboard focus");
      if (!view.installPlan?.ready) {
        const description = (start.getAttribute("aria-describedby") ?? "").split(/\s+/)
          .map(id => document.getElementById(id)?.textContent ?? "").join(" ");
        assert(description.includes("Install waits"), "Waiting Install has no reason");
      }
    });
  }

  await test("install.plan_findings_replace_the_earlier_folder_findings", async () => {
    const view = copy(ready);
    const previous = states.find(value => value.id === "w2-blocker-notWritable").install;
    view.install.blockers = copy(previous.blockers);
    view.install.ready = false;
    view.install.warnings = copy(states.find(value => value.id === "w2-several-notices").install.warnings);
    await window.gdlCheck.show(view);
    equal(art.sheetFor("w2", store.state), art.SHEET.w2None);
    equal(button("page.w2.install").getAttribute("aria-disabled"), null);
    assert(!root().textContent.includes(words("page.w2.refusal")), "An obsolete folder refusal survived the plan");
    equal(root().querySelectorAll(".gdl-notice").length, 0);
  });

  await test("install.free_space_is_shown_before_a_plan_and_unknown_space_is_not_zero", async () => {
    for (const availableBytes of [empty.install.availableBytes, null]) {
      const view = copy(empty);
      view.install.availableBytes = availableBytes;
      await window.gdlCheck.show(view);
      const space = document.getElementById("w2-space");
      const expected = availableBytes === null ? words("page.w2.space.unknown") : words("page.w2.space.free", {
        free: dom.A.bytes(availableBytes, view.session.launcher.platform), volume: dom.A.path(view.install.volume),
      });
      assert(space.textContent.includes(expected), "Space before planning was omitted or invented");
    }
  });

  await test("install.details_preserve_the_full_source_path_and_untrusted_title", async () => {
    const view = copy(states.find(value => value.id === "w2-details"));
    view.source.title = "<disc> synthetic title";
    view.source.path = "C:\\synthetic\\<disc>\\a very long source name.iso";
    await window.gdlCheck.show(view);
    assert(root().textContent.includes(view.source.title), "Details lost the supplied disc title");
    assert([...root().querySelectorAll(".gdl-path")].some(node => node.textContent === view.source.path),
      "Details shortened or changed the source path");
    equal(root().querySelector("disc"), null);
    assert(root().textContent.includes(words("page.w2.details.read")), "Details lost the read-only explanation");
    assert(!root().textContent.includes("undefined"), "Details exposed an absent value");
    assert(!root().textContent.includes("null"), "Details exposed an absent value");
  });

  await test("install.details_omit_unknown_disc_metadata_and_size", async () => {
    const view = copy(states.find(value => value.id === "w2-details"));
    Object.assign(view.source, { title: null, console: null, region: null, serial: null, revision: null, sizeBytes: null });
    await window.gdlCheck.show(view);
    const labels = [...root().querySelectorAll("dt")].map(node => node.textContent);
    assert(!labels.includes(words("page.w2.details.disc")), "Unknown disc facts acquired a row");
    assert(!labels.includes(words("page.w2.details.size")), "Unknown size acquired a row");
    assert(labels.includes(words("page.w2.details.file")), "Unknown metadata hid the supplied path");
    assert(root().textContent.includes(words("page.w2.disc.untitled")), "A titleless disc has no honest fallback");
    assert(!root().textContent.includes("undefined"), "Unknown metadata exposed undefined");
    assert(!root().textContent.includes("null"), "Unknown metadata exposed null");
  });

  await test("install.dragging_changes_the_source_step_without_hiding_the_folder", async () => {
    await window.gdlCheck.show(states.find(value => value.id === "w2-drag-over"));
    assert(root().textContent.includes(words("page.w2.disc.dragOver")), "The dropped file has no release instruction");
    assert([...root().querySelectorAll(".gdl-path")].some(node => node.textContent === empty.install.path),
      "Dragging hid the destination");
    assert(button("page.w2.folder.change"), "Dragging removed the destination chooser");
    equal(button("page.w2.disc.choose"), undefined);
  });

  await test("install.only_the_file_refusals_that_need_guidance_offer_which_files", async () => {
    for (const suffix of ["unsupportedContainer", "archive", "unrecognized", "otherGame", "hashMismatch"]) {
      await window.gdlCheck.show(states.find(value => value.id === `w2-source-${suffix}`));
      const guidance = [...root().querySelectorAll("button")]
        .some(node => node.textContent === words("common.whichFiles"));
      equal(guidance, ["unsupportedContainer", "archive", "unrecognized"].includes(suffix));
    }
  });

  await test("install.destination_actions_keep_the_native_destination_rules", () => {
    const cases = [
      ["system.unsupported", "unsupported", []],
      ["folder.alphaInstall", "alphaName", ["useDefaultFolder", "chooseFolder"]],
      ["folder.alphaInstall", "alphaInstall", ["useDefaultFolder", "chooseFolder"]],
      ["folder.collision", "collision", ["useSuggestedFolder", "useDefaultFolder", "chooseFolder"]],
      ["folder.notDirectory", "unreachable", ["chooseFolder", "useDefaultFolder"]],
      ["folder.notDirectory", "notDirectory", ["chooseFolder", "useDefaultFolder"]],
      ["folder.notWritable", "notWritable", ["chooseFolder", "useDefaultFolder"]],
      ["folder.links", "links", ["chooseFolder", "useDefaultFolder"]],
      ["folder.ignoresCase", "ignoresCase", ["chooseFolder", "useDefaultFolder"]],
      ["folder.noexec", "noexec", ["chooseFolder", "useDefaultFolder"]],
      ["folder.insideInstallation", "insideInstallation", ["chooseFolder", "useDefaultFolder"]],
      ["path.tooLong", "pathTooLong", ["chooseFolder", "useDefaultFolder"]],
      ["space.insufficient", "space", ["chooseFolder", "retry"]],
    ];
    for (const [code, rule, actions] of cases) equal(install.destinationActions({ code, rule, args: {} }), actions);
  });

  await test("install.check_mode_mount_does_not_inspect_or_consume_forwarded_paths", async () => {
    await controlled({}, () => { throw new Error("An automatic command escaped check mode"); }, async ({ controller, calls }) => {
      store.event("open-paths", { paths: ["/synthetic/first.iso", "/synthetic/second.iso"], from: "secondStart" });
      await settled();
      controller.mount();
      await settled();
      equal(calls, []);
      equal(store.state.install.source, null);
    });
  });

  await test("install.source_selection_uses_the_native_slot_then_plans_its_exact_path", async () => {
    const chosen = "/synthetic/<disc>.iso";
    await controlled({}, (name, args) => {
      if (name === "pick_source") return source(chosen);
      if (name === "plan_install") return plan(args.folder);
      throw new Error(`Unexpected command ${name}`);
    }, async ({ controller, calls, announcements }) => {
      await controller.chooseSource();
      equal(calls, [{ name: "pick_source", args: { slot: "gamecube" } },
        { name: "plan_install", args: { source: chosen, folder: empty.install.path } }]);
      equal(store.state.install.source.path, chosen);
      equal(store.state.install.plan.planId, "synthetic-plan");
      assert(announcements.length > 0, "A recognised source was not announced");
    });
  });

  await test("install.cancelled_pickers_keep_the_current_source_folder_and_plan", async () => {
    const initial = { source: copy(ready.source), plan: copy(ready.installPlan) };
    await controlled(initial, () => null, async ({ controller, calls }) => {
      const before = copy(store.state.install);
      await controller.chooseSource();
      await controller.chooseFolder();
      equal(calls, [{ name: "pick_source", args: { slot: "gamecube" } }, { name: "pick_folder", args: {} }]);
      equal(store.state.install.source, before.source);
      equal(store.state.install.folder, before.folder);
      equal(store.state.install.plan, before.plan);
    });
  });

  await test("install.repeated_picker_actions_open_one_dialog_until_it_returns", async () => {
    for (const [method, command] of [["chooseSource", "pick_source"], ["chooseFolder", "pick_folder"]]) {
      const pending = deferred();
      await controlled({}, () => pending.promise, async ({ controller, calls }) => {
        const first = controller[method]();
        const second = controller[method]();
        await settled();
        equal(calls.map(call => call.name), [command]);
        pending.resolve(null);
        await Promise.all([first, second]);
        await controller[method]();
        equal(calls.map(call => call.name), [command, command]);
      });
    }
  });

  await test("install.a_newer_source_reply_wins_over_an_older_reply_and_rejection", async () => {
    for (const fails of [false, true]) {
      const old = deferred();
      await controlled({}, (name, args) => {
        if (name === "source_identify") return args.path.endsWith("old.iso") ? old.promise : source(args.path);
        if (name === "plan_install") return plan(args.folder, "new-plan");
        throw new Error(`Unexpected command ${name}`);
      }, async ({ controller }) => {
        const pending = controller.source("/synthetic/old.iso");
        await settled();
        await controller.source("/synthetic/new.iso");
        if (fails) old.reject(refusal("old source failure")); else old.resolve(source("/synthetic/old.iso"));
        await pending;
        equal(store.state.install.source.path, "/synthetic/new.iso");
        equal(store.state.install.plan.planId, "new-plan");
        assert(!store.state.install.error, "An old source failure replaced a newer choice");
      });
    }
  });

  await test("install.a_closed_picker_allows_another_choice_while_its_plan_is_pending", async () => {
    const oldPlan = deferred();
    let picks = 0;
    await controlled({}, (name, args) => {
      if (name === "pick_source") return source(`/synthetic/choice-${++picks}.iso`);
      if (name === "plan_install") return args.source.endsWith("choice-1.iso") ? oldPlan.promise : plan(args.folder, "second-plan");
      throw new Error(`Unexpected command ${name}`);
    }, async ({ controller }) => {
      const first = controller.chooseSource();
      await settled();
      await controller.chooseSource();
      equal(picks, 2);
      oldPlan.resolve(plan(empty.install.path, "first-plan"));
      await first;
      equal(store.state.install.source.path, "/synthetic/choice-2.iso");
      equal(store.state.install.plan.planId, "second-plan");
    });
  });

  await test("install.source_and_folder_pickers_share_one_native_dialog_at_a_time", async () => {
    const pending = deferred();
    await controlled({}, () => pending.promise, async ({ controller, calls }) => {
      const sourcePick = controller.chooseSource();
      await controller.chooseFolder();
      equal(calls.map(call => call.name), ["pick_source"]);
      pending.resolve(null);
      await sourcePick;
      await controller.chooseFolder();
      equal(calls.map(call => call.name), ["pick_source", "pick_folder"]);
    });
  });

  await test("install.a_drop_supersedes_an_open_source_picker", async () => {
    const chooser = deferred();
    await controlled({}, (name, args) => {
      if (name === "pick_source") return chooser.promise;
      if (name === "source_identify") return source(args.path);
      if (name === "plan_install") return plan(args.folder);
      throw new Error(`Unexpected command ${name}`);
    }, async ({ controller, calls }) => {
      const pending = controller.chooseSource();
      await settled();
      await controller.source("/synthetic/drop.iso");
      chooser.resolve(source("/synthetic/chosen.iso"));
      await pending;
      equal(store.state.install.source.path, "/synthetic/drop.iso");
      equal(calls.filter(call => call.name === "source_identify"),
        [{ name: "source_identify", args: { path: "/synthetic/drop.iso", slot: "gamecube" } }]);
    });
  });

  await test("install.refused_sources_are_announced_without_starting_a_plan", async () => {
    const refused = states.find(value => value.id === "w2-source-otherGame").source;
    await controlled({}, () => copy(refused), async ({ controller, calls, alerts }) => {
      await controller.source(refused.path);
      equal(calls, [{ name: "source_identify", args: { path: refused.path, slot: "gamecube" } }]);
      equal(store.state.install.source, refused);
      equal(store.state.install.plan, null);
      const error = refused.problem;
      const title = words([`error.${error.code}.${error.rule}.title`, `error.${error.code}.title`], error.args);
      const body = words([`error.${error.code}.${error.rule}.body`, `error.${error.code}.body`], error.args);
      equal(alerts.length, 1);
      equal(alerts[0][2], `${title} ${body}`);
    });
  });

  await test("install.only_the_last_debounced_folder_is_inspected", async () => {
    await controlled({}, (name, args) => {
      assert(name === "install_inspect", "An empty source started another command");
      return status(args.path);
    }, async ({ controller, calls }) => {
      const first = controller.inspect("/synthetic/first");
      const second = controller.inspect("/synthetic/second");
      await Promise.all([first, second]);
      equal(calls, [{ name: "install_inspect", args: { path: "/synthetic/second" } }]);
      equal(store.state.install.folder, "/synthetic/second");
      equal(store.state.install.status.path, "/synthetic/second");
    });
  });

  await test("install.a_late_folder_read_cannot_replace_a_later_picker_choice", async () => {
    const old = deferred();
    await controlled({}, (name, args) => {
      if (name === "install_inspect") return old.promise;
      if (name === "pick_folder") return status("/synthetic/new-folder");
      throw new Error(`Unexpected command ${name}`);
    }, async ({ controller, calls }) => {
      const pending = controller.inspect("/synthetic/old-folder");
      await new Promise(resolve => setTimeout(resolve, 450));
      assert(calls.some(call => call.name === "install_inspect"), "The first inspection never began");
      await controller.chooseFolder();
      old.reject(refusal("old folder failure"));
      await pending;
      equal(store.state.install.folder, "/synthetic/new-folder");
      equal(store.state.install.status.path, "/synthetic/new-folder");
      assert(!store.state.install.error, "An old folder failure replaced the chosen folder");
    });
  });

  await test("install.pending_plans_are_invalidated_when_the_source_changes", async () => {
    const old = deferred();
    await controlled({}, (name, args) => {
      if (name === "source_identify") return source(args.path);
      if (name === "plan_install") return args.source.endsWith("old.iso") ? old.promise : plan(args.folder, "new-plan");
      throw new Error(`Unexpected command ${name}`);
    }, async ({ controller }) => {
      const pending = controller.source("/synthetic/old.iso");
      await settled();
      await controller.source("/synthetic/new.iso");
      old.reject(refusal("old plan failure"));
      await pending;
      equal(store.state.install.plan.planId, "new-plan");
      assert(!store.state.install.error, "An obsolete plan failure replaced the current plan");
    });
  });

  await test("install.pending_plans_are_invalidated_when_the_folder_changes", async () => {
    const old = deferred();
    await controlled({}, (name, args) => {
      if (name === "source_identify") return source(args.path);
      if (name === "pick_folder") return status("/synthetic/new-folder");
      if (name === "plan_install") return args.folder === empty.install.path ? old.promise : plan(args.folder, "new-folder-plan");
      throw new Error(`Unexpected command ${name}`);
    }, async ({ controller }) => {
      const pending = controller.source("/synthetic/source.iso");
      await settled();
      await controller.chooseFolder();
      old.resolve(plan(empty.install.path, "old-folder-plan"));
      await pending;
      equal(store.state.install.folder, "/synthetic/new-folder");
      equal(store.state.install.plan.planId, "new-folder-plan");
      equal(store.state.install.plan.destination, "/synthetic/new-folder");
    });
  });

  await test("install.a_new_source_prevents_starting_the_old_plan_while_it_is_identified", async () => {
    const pending = deferred();
    await controlled({ source: copy(ready.source), plan: copy(ready.installPlan) }, () => pending.promise,
      async ({ controller, calls }) => {
        const read = controller.source("/synthetic/new.iso");
        await settled();
        equal(store.state.install.sourceReading, true);
        await controller.start();
        equal(calls.map(call => call.name), ["source_identify"]);
        pending.resolve(copy(states.find(value => value.id === "w2-source-unrecognized").source));
        await read;
        equal(store.state.install.plan, null);
      });
  });

  await test("install.details_changes_do_not_cancel_a_pending_source_read", async () => {
    const pending = deferred();
    await controlled({}, (name, args) => name === "source_identify" ? pending.promise : plan(args.folder),
      async ({ controller }) => {
        const read = controller.source("/synthetic/current.iso");
        await settled();
        store.set({ ui: { ...store.state.ui, detailsOpen: true } });
        await settled();
        pending.resolve(source("/synthetic/current.iso"));
        await read;
        equal(store.state.install.source.path, "/synthetic/current.iso");
        equal(store.state.install.plan.planId, "synthetic-plan");
      });
  });

  await test("install.router_redraws_keep_the_pending_picker_and_its_result", async () => {
    const pending = deferred();
    await rendered((name, args) => {
      if (name === "pick_source") return pending.promise;
      if (name === "plan_install") return plan(args.folder);
      throw new Error(`Unexpected command ${name}`);
    }, async calls => {
      button("page.w2.disc.choose").click();
      await settled();
      assert(root().textContent.includes(words("page.w2.disc.reading")), "The pending picker never redrew its status");
      button("common.details").click();
      await settled();
      pending.resolve(source("/synthetic/current.iso"));
      await settled();
      await settled();
      equal(store.state.install.source.path, "/synthetic/current.iso");
      equal(store.state.install.plan.planId, "synthetic-plan");
      equal(button("page.w2.install").getAttribute("aria-disabled"), null);
      equal(calls.map(call => call.name), ["pick_source", "plan_install"]);
    });
  });

  await test("install.router_navigation_disposes_a_pending_picker", async () => {
    const pending = deferred();
    await rendered(() => pending.promise, async calls => {
      button("page.w2.disc.choose").click();
      await settled();
      router.go("w1");
      const before = copy(store.state.install);
      pending.resolve(source("/synthetic/late.iso"));
      await settled();
      equal(router.current().id, "w1");
      equal(store.state.install, before);
      equal(calls.map(call => call.name), ["pick_source"]);
    });
  });

  await test("install.disposal_discards_pending_reads_and_their_failures", async () => {
    for (const fails of [false, true]) {
      const pending = deferred();
      await controlled({}, () => pending.promise, async ({ controller }) => {
        const read = controller.source("/synthetic/late.iso");
        await settled();
        controller.dispose();
        const before = copy(store.state.install);
        if (fails) pending.reject(refusal("late source failure")); else pending.resolve(source("/synthetic/late.iso"));
        await read;
        equal(store.state.install, before);
      });
    }
  });

  await test("install.first_forwarded_and_dropped_paths_are_read_once", async () => {
    await controlled({}, (name, args) => {
      if (name === "install_inspect") return status(args.path);
      if (name === "source_identify") return source(args.path);
      if (name === "plan_install") return plan(args.folder);
      throw new Error(`Unexpected command ${name}`);
    }, async ({ calls }) => {
      store.event("open-paths", { paths: ["/synthetic/first.iso", "/synthetic/ignored.iso"], from: "secondStart" });
      await settled();
      await settled();
      store.event("tauri://drag-enter", { paths: ["/synthetic/drop.iso"], position: { x: 1, y: 2 } });
      store.event("tauri://drag-drop", { paths: ["/synthetic/drop.iso", "/synthetic/ignored-drop.iso"], position: { x: 1, y: 2 } });
      await settled();
      await settled();
      store.set({ ui: { ...store.state.ui, detailsOpen: true } });
      await settled();
      equal(calls.filter(call => call.name === "source_identify"), [
        { name: "source_identify", args: { path: "/synthetic/first.iso", slot: "gamecube" } },
        { name: "source_identify", args: { path: "/synthetic/drop.iso", slot: "gamecube" } },
      ]);
      equal(store.state.install.dragging, false);
    }, { checking: false });
  });

  await test("install.entry_reads_only_the_first_native_forwarded_path", async () => {
    await controlled({}, (name, args) => {
      if (name === "source_identify") return source(args.path);
      if (name === "plan_install") return plan(args.folder);
      throw new Error(`Unexpected command ${name}`);
    }, async ({ calls }) => {
      await settled();
      await settled();
      equal(calls.filter(call => call.name === "source_identify"),
        [{ name: "source_identify", args: { path: "/synthetic/entry.iso", slot: "gamecube" } }]);
      equal(store.state.session.paths, []);
    }, { checking: false, beforeMount: () => store.set({ session: { ...store.state.session,
      paths: ["/synthetic/entry.iso", "/synthetic/ignored.iso"] } }) });
  });

  await test("install.the_default_folder_comes_from_native_code", async () => {
    await controlled({}, (name, args) => {
      if (name === "install_default") return { path: "/synthetic/native-default" };
      if (name === "install_inspect") return status(args.path);
      throw new Error(`Unexpected command ${name}`);
    }, async ({ controller, calls }) => {
      await controller.useDefault();
      equal(calls, [{ name: "install_default", args: {} },
        { name: "install_inspect", args: { path: "/synthetic/native-default" } }]);
      equal(store.state.install.folder, "/synthetic/native-default");
    });
  });

  await test("install.the_suggested_folder_is_used_exactly_as_native_code_supplied_it", async () => {
    const collision = copy(states.find(value => value.id === "w2-blocker-collision").install);
    collision.suggested = "/synthetic/native suggestion";
    await controlled({ status: collision }, (name, args) => {
      assert(name === "install_inspect", "Using a suggestion opened another command");
      return args.path === collision.path ? collision : status(args.path);
    }, async ({ controller, calls }) => {
      await controller.useSuggested();
      equal(calls, [{ name: "install_inspect", args: { path: collision.path } },
        { name: "install_inspect", args: { path: collision.suggested } }]);
      equal(store.state.install.folder, collision.suggested);
    });
  });

  await test("install.wrong_slot_handover_is_gated_by_the_visible_expansions", async () => {
    const wrong = copy(states.find(value => value.id === "w2-wrong-slot").source);
    for (const expansionsShown of [false, true]) {
      await controlled({ source: wrong }, () => { throw new Error("Handover started native work"); }, async ({ controller, routes }) => {
        store.set({ session: { ...store.state.session, expansionsShown } });
        await controller.otherSlot();
        equal(routes.length, Number(expansionsShown));
        if (expansionsShown) {
          equal(routes[0].id, "w7");
          equal(routes[0].params, { slot: "n64", path: wrong.path });
          equal(store.state.expansion.expansion, "n64");
          equal(store.state.expansion.source, null);
        }
      });
    }
  });

  await test("install.a_current_ready_plan_starts_once_and_keeps_early_events", async () => {
    const pending = deferred();
    const events = copy(states.find(value => value.id === "w3-install").events);
    await controlled({ source: copy(ready.source), plan: copy(ready.installPlan) }, (name, args) => {
      assert(name === "job_start", "Starting an accepted plan made another command");
      for (const event of events) args.events.onmessage(event);
      return pending.promise;
    }, async ({ controller, calls, routes }) => {
      const first = controller.start();
      const second = controller.start();
      await settled();
      equal(calls.length, 1);
      equal(Object.keys(calls[0].args).sort(), ["events", "planId"]);
      equal(calls[0].args.planId, ready.installPlan.planId);
      pending.resolve({ jobId: events[0].jobId });
      await Promise.all([first, second]);
      equal(store.state.job.jobId, events[0].jobId);
      equal(store.state.job.from, "w2");
      equal(store.state.job.progress, events.at(-1));
      equal(routes.map(route => route.id), ["w3"]);
    });
  });

  await test("install.accepted_work_keeps_its_terminal_event_after_the_page_is_left", async () => {
    const pending = deferred();
    const events = copy(states.find(value => value.id === "w3-install").events);
    const finished = copy(states.find(value => value.id === "w3-cancelled").events.find(event => event.kind === "finished"));
    let channel;
    await controlled({ source: copy(ready.source), plan: copy(ready.installPlan) }, (name, args) => {
      assert(name === "job_start", "Accepting work started an unrelated command");
      channel = args.events;
      for (const event of [...events, finished]) channel.onmessage(event);
      return pending.promise;
    }, async ({ controller, routes }) => {
      const start = controller.start();
      await settled();
      controller.dispose();
      pending.resolve({ jobId: events[0].jobId });
      await start;
      equal(store.state.job.finished, finished);
      equal(store.state.job.from, "w2");
      equal(routes.map(route => route.id), ["w3"]);
      const completed = copy(store.state.job);
      channel.onmessage(events.at(-1));
      equal(store.state.job, completed);
    });
  });

  await test("install.failed_reads_keep_their_native_error_for_retry", async () => {
    const failure = refusal("synthetic source refusal");
    let attempts = 0;
    await controlled({}, (name, args) => {
      if (name === "source_identify") {
        attempts += 1;
        if (attempts === 1) throw failure;
        return source(args.path);
      }
      if (name === "plan_install") return plan(args.folder);
      throw new Error(`Unexpected command ${name}`);
    }, async ({ controller }) => {
      await controller.source("/synthetic/retry.iso");
      equal(store.state.install.error, failure);
      await controller.retry();
      equal(attempts, 2);
      equal(store.state.install.source.path, "/synthetic/retry.iso");
      assert(!store.state.install.error, "A successful retry kept the old failure");
    });
  });
  await window.gdlCheck.show(welcome);
});

window.gdlPageTestGroups.push(async ({ test, equal, assert, dom }) => {
  const marble = await import(new URL("js/marble.js", location.href));

  await test("marble.crc32_of_123456789_is_cbf43926", () => {
    equal(marble.crc32("123456789"), 0xcbf43926);
  });
  await test("marble.the_approved_words_sit_where_build8_put_them", async () => {
    await marble.ready();
    equal(marble.place("w1 Gauntlet", "Gauntlet", 64), { x: 298, y: 117 });
    equal(marble.place("w1 Dark Legacy", "Dark Legacy", 34), { x: 267, y: 380 });
    equal(marble.place("Install", "Install", 40), { x: 29, y: 338 });
    equal(marble.place("Details", "Details", 34), { x: 13, y: 224 });
  });
  await test("marble.wording_keys_keep_the_approved_seeds", () => {
    const approved = [
      ["page.w1.title.top", "w1 Gauntlet", 64],
      ["page.w1.title.bottom", "w1 Dark Legacy", 34],
      ["page.w1.install", "Install", 40],
      ["page.w1.installed", "I already have it installed", 34],
      ["page.w2.title", "w2 Install title", 42],
      ["page.w2.install", "Install", 38],
      ["page.w2.step1", "step Your disc image", 34],
      ["page.w2.step2", "step Where to install", 34],
      ["page.w2.disc.chooseAnother", "Choose another...", 29],
      ["page.w2.folder.change", "Change...", 29],
      ["page.w2.refusal", "run-in Can&#39;t install here.", 30],
      ["page.w5.yourGame", "w5 Your game", 46],
      ["page.w5.update.seeNew", "See what's new", 34],
      ["page.w5.older.open", "Open the installed launcher", 34],
      ["page.w5.openFolder", "Open the game folder", 34],
      ["page.w5.openSaves", "Open the saves folder", 34],
      ["action.useDefaultFolder", "Use the default folder", 34],
      ["common.play", "Play", 84],
      ["common.details", "Details", 34],
      ["common.note", "run-in Note.", 30],
    ];
    for (const [key, seed, size] of approved) {
      const text = dom.say(dom.el("span"), key).textContent;
      equal(marble.place(key, text, size), marble.place(seed, text, size));
    }
  });
  await test("marble.the_same_key_sits_in_the_same_place", () => {
    const first = marble.place("test.first", "synthetic", 34);
    equal(marble.place("test.first", "synthetic", 34), first);
  });
  await test("marble.two_keys_sit_apart", () => {
    const first = marble.place("test.first", "synthetic", 34);
    const second = marble.place("test.second", "synthetic", 34);
    assert(first.x !== second.x || first.y !== second.y, "Distinct seeds used the same place");
  });
  await test("marble.every_place_is_on_the_tile", () => {
    for (const key of ["test.first", "test.second", "test.third", "é😀"]) {
      const { x, y } = marble.place(key, "synthetic", 34);
      assert(Number.isInteger(x) && Number.isInteger(y) && x >= 0 && x < 420 && y >= 0 && y < 420,
        "A marble coordinate left the tile");
    }
  });
  await test("marble.text_length_counts_unicode_characters", () => {
    equal(marble.place("test.unicode", "😀", 34), marble.place("test.unicode", "x", 34));
  });
});

window.gdlPageTestGroups.push(async ({ test, equal, assert, rejects, dom }) => {
  const [words, items, notices, errors, technical, dialogs, marks, facts, bars, stacks] = await Promise.all([
    import(new URL("js/components/word.js", location.href)),
    import(new URL("js/components/item.js", location.href)),
    import(new URL("js/components/notice.js", location.href)),
    import(new URL("js/components/error.js", location.href)),
    import(new URL("js/components/tech.js", location.href)),
    import(new URL("js/components/dialog.js", location.href)),
    import(new URL("js/components/marks.js", location.href)),
    import(new URL("js/components/facts.js", location.href)),
    import(new URL("js/components/bar.js", location.href)),
    import(new URL("js/components/stack.js", location.href)),
  ]);
  await test("marble.decorative_copies_leave_one_accessible_word", () => {
    const heading = words.word("page.w1.title.top", { tag: "h1", size: 64 });
    equal(heading.children.length, 2);
    equal(heading.querySelector(".gdl-soft").getAttribute("aria-hidden"), "true");
    equal(heading.querySelector(".gdl-marble").getAttribute("aria-hidden"), null);
    equal(heading.style.getPropertyValue("--mx"), "298px");
    equal(heading.style.getPropertyValue("--my"), "117px");
    const button = items.item("common.details");
    equal(button.type, "button");
    equal(button.children.length, 4);
    equal(button.querySelectorAll('[aria-hidden="true"]').length, 3);
    for (const child of button.children) equal(child.textContent, "Details");
    equal(button.querySelector(".gdl-label").getAttribute("aria-hidden"), null);
    const runIn = notices.runIn("common.note");
    equal(runIn.tagName, "STRONG");
    equal(runIn.querySelectorAll('[aria-hidden="true"]').length, 1);
  });
  await test("marble.waiting_actions_are_focusable_and_never_activate", async () => {
    let activated = 0;
    const button = items.item("common.play", { waiting: true, describedBy: "synthetic-reason",
      onActivate: () => { activated += 1; } });
    equal(button.disabled, false);
    equal(button.tabIndex, 0);
    equal(button.getAttribute("aria-describedby"), "synthetic-reason");
    button.click();
    equal(activated, 0);
    button.removeAttribute("aria-disabled");
    button.click();
    equal(activated, 1);
    await rejects(() => items.item("common.play", { waiting: true }));
    await rejects(() => items.item("common.details", { expanded: false }));
  });
  await test("marble.errors_offer_only_their_actions_and_keep_exact_details", () => {
    let retried = 0;
    const block = errors.errorBlock({ code: "folder.collision", rule: "present",
      args: { path: "/synthetic/<file>" }, detail: "<b>exact diagnostic</b>", changes: "none", actions: ["retry"] }, {
      context: { actions: { retry: () => { retried += 1; } } },
    });
    equal(block.querySelector('[role="alert"] .gdl-path').textContent, "/synthetic/<file>");
    equal(block.querySelectorAll(".is-sel").length, 1);
    equal(block.querySelectorAll("button").length, 2);
    block.querySelector(".is-sel").click();
    equal(retried, 1);
    const region = block.querySelector(".gdl-tech");
    equal(region.textContent, "folder.collision (present)\n<b>exact diagnostic</b>");
    equal(region.querySelector("b"), null);
    assert(region.parentElement.hidden, "Details started expanded");
    const disclosure = block.querySelector('[aria-controls]');
    disclosure.click();
    equal(disclosure.getAttribute("aria-expanded"), "true");
    equal(region.parentElement.hidden, false);
  });
  await test("marble.arguments_keep_the_type_of_their_rule", () => {
    equal(errors.typedArguments({ code: "folder.protected", rule: "protected", args: { folder: "windows" } }).folder,
      dom.A.value("knownFolder", "windows"));
    equal(errors.typedArguments({ code: "internal", rule: "noGameLog", args: { folder: "/synthetic/game" } }).folder,
      dom.A.path("/synthetic/game"));
    equal(errors.typedArguments({ code: "payload.damaged", rule: "otherVersion", args: { found: "1.0.1" } }).found,
      dom.A.version("1.0.1"));
    equal(errors.typedArguments({ code: "source.wrongSlot", rule: "wrongSlot", args: { found: "n64" } }).found,
      dom.A.value("console", "n64"));
    equal(errors.typedArguments({ code: "space.insufficient", args: { needed: 1024 } }, "windows-x64").needed,
      dom.A.bytes(1024, "windows-x64"));
  });
  await test("marble.probe_output_stays_in_technical_details", () => {
    const note = notices.notice({ rule: "probeFailed", args: { status: 1,
      startError: "synthetic start", firstLine: "<b>synthetic first</b>", stderrTail: "synthetic stderr" }, detail: "synthetic detail" });
    const line = note.querySelector("p");
    assert(!line.textContent.includes("synthetic"), "A raw probe message leaked into the short explanation");
    const region = note.querySelector(".gdl-tech");
    for (const text of ["synthetic detail", "synthetic start", "<b>synthetic first</b>", "synthetic stderr"]) {
      assert(region.textContent.includes(text), "A probe diagnostic was lost");
    }
    equal(region.querySelector("b"), null);
    assert(region.closest('[hidden]'), "The probe details were not behind the disclosure");
  });
  await test("marble.notice_values_use_their_readable_names", () => {
    const shadowed = notices.noticeDetails({ rule: "shadowed", args: { place: "installationAssets" } });
    equal(shadowed.textContent, "It plays the copy in the installation's assets folder, not this one.");
    equal(shadowed.querySelector(".gdl-path"), null);
    const path = notices.noticeDetails({ rule: "cloudSynced", args: { path: "/synthetic/game" } }, {
      bodyKey: "error.folder.links.body",
    });
    equal(path.querySelector(".gdl-path").textContent, "/synthetic/game");
  });
  await test("marble.technical_regions_scroll_inside_their_named_floor", async () => {
    const frame = technical.tech("synthetic\nlog", "page.w15a.log", { scroll: true });
    assert(frame.classList.contains("gdl-floor"), "The stationary frame lacks its floor");
    const region = frame.firstElementChild;
    equal(region.getAttribute("role"), "region");
    equal(region.tabIndex, 0);
    equal(region.classList.contains("gdl-floor"), false);
    equal(region.classList.contains("gdl-tech-scroll"), true);
    assert(region.getAttribute("aria-label"), "The region has no accessible name");
    await rejects(() => technical.tech("synthetic", ""));
  });
  await test("marble.marks_facts_and_navigation_keep_their_semantics", () => {
    for (const kind of ["tick", "ring", "wedge", "cross"]) {
      const mark = marks.mark(kind);
      equal(mark.namespaceURI, "http://www.w3.org/2000/svg");
      equal(mark.getAttribute("aria-hidden"), "true");
      equal(mark.getAttribute("viewBox"), "0 0 20 20");
      assert(mark.querySelector("path"), "A state mark has no drawing");
    }
    const list = facts.facts([{ label: "page.w5.folder", value: dom.pathSpan("/synthetic/game") }]);
    equal(list.tagName, "DL");
    equal(list.querySelector("dd .gdl-path").textContent, "/synthetic/game");
    const ribbon = bars.nav([{ id: "play", key: "common.play" }, { id: "expansions", key: "common.expansions" }], "play");
    equal(ribbon.querySelectorAll('[aria-current="page"]').length, 1);
    equal(ribbon.querySelector('[aria-current="page"]').textContent, "Play");
    equal(ribbon.querySelectorAll("a").length, 0);
    assert(stacks.stack([items.item("common.play")]).classList.contains("gdl-floor"), "An action stack lacks its floor");
  });
  await test("marble.dialog_escape_chooses_safety_and_returns_focus", () => {
    let safe = 0;
    let other = 0;
    const trigger = dom.el("button", { type: "button", class: "is-sel" }, "synthetic trigger");
    const modal = dialogs.dialog({ id: "synthetic-dialog", title: "dialog.stop.title", body: "dialog.stop.body",
      safe: "dialog.stop.keep", other: "dialog.stop.confirm", onSafe: () => { safe += 1; }, onOther: () => { other += 1; } });
    const host = dom.el("div", { class: "gdl" }, [trigger, modal]);
    document.body.append(host);
    try {
      equal(host.querySelectorAll(".is-sel").length, 1);
      trigger.focus();
      dialogs.showDialog(modal);
      assert(document.activeElement === modal.querySelector(".is-sel"), "The dialog did not focus its safe action");
      equal(host.querySelectorAll(".is-sel").length, 1);
      equal(modal.querySelector(".gdl-dialog-scroll").classList.contains("gdl-sheet-w2-details"), true);
      modal.dispatchEvent(new Event("cancel", { cancelable: true }));
      equal(modal.open, false);
      equal(safe, 1); equal(other, 0);
      assert(document.activeElement === trigger, "The dialog lost its triggering action");
      assert(trigger.classList.contains("is-sel"), "The page lost its selected action");
      equal(host.querySelectorAll(".is-sel").length, 1);
    } finally {
      if (modal.open) modal.close();
      host.remove();
    }
  });
});

window.gdlPageTestGroups.push(async ({ test, equal, assert, dom }) => {
  const [store, router, ipc, welcome, about] = await Promise.all([
    import(new URL("js/store.js", location.href)),
    import(new URL("js/router.js", location.href)),
    import(new URL("js/ipc.js", location.href)),
    import(new URL("js/pages/w1.js", location.href)),
    import(new URL("js/pages/w17.js", location.href)),
  ]);
  const states = await ipc.call("selfcheck_states");
  const base = states.find(view => view.id === "w1");
  const aboutView = states.find(view => view.id === "w17");
  const copy = value => JSON.parse(JSON.stringify(value));
  const root = () => document.getElementById("gdl-root");
  const action = (id, host = root()) => host.querySelector(`[data-focus="${id}"]`);
  const words = (key, args = {}) => dom.say(dom.el("span"), key, args).textContent;
  const settled = () => new Promise(resolve => setTimeout(resolve, 0));

  /** Attaches a page with synthetic command answers and keeps its cleanup paired. */
  async function mounted(module, view, options, task) {
    await window.gdlCheck.show(view);
    const page = module.render({ ...store.state, checking: false, ...options });
    root().replaceChildren(page.body);
    const cleanup = page.mount?.();
    try { await task(page.body); }
    finally { cleanup?.(); await window.gdlCheck.show(base); }
  }

  await test("welcome.and_about_check_views_do_not_start_native_work", async () => {
    const before = ipc.calls().length;
    for (const view of states.filter(view => ["W1", "W17"].includes(view.page))) {
      await window.gdlCheck.show(view);
      equal(ipc.calls().length, before);
      equal(root().querySelectorAll("h1").length, 1);
      equal(window.gdlCheck.missingStrings(), []);
    }
  });

  await test("welcome.details_control_the_explanation_and_have_one_selected_action", async () => {
    await window.gdlCheck.show(base);
    equal(root().querySelectorAll("header").length, 0);
    equal(root().querySelectorAll(".is-sel").length, 1);
    equal(action("install").classList.contains("is-sel"), true);
    equal(action("details").getAttribute("aria-controls"), "w1-said");
    equal(action("details").getAttribute("aria-expanded"), "false");
    action("details").click();
    await settled();
    equal(action("details").getAttribute("aria-expanded"), "true");
    assert(document.getElementById("w1-said").textContent.includes(words("page.w1.details.alpha")),
      "The expanded explanation lost its installation boundary");
    assert(action("which-files"), "The expanded explanation has no file guidance");
    action("details").click();
    await settled();
    equal(action("details").getAttribute("aria-expanded"), "false");
    equal(action("which-files"), null);
  });

  await test("welcome.remembered_installations_do_not_add_a_menu", async () => {
    await window.gdlCheck.show(base);
    const ordinary = root().querySelector("main").textContent;
    await window.gdlCheck.show(states.find(view => view.id === "w1-known-installations"));
    equal(root().querySelector("main").textContent, ordinary);
  });

  await test("welcome.install_uses_only_an_explicit_directory_or_the_suggestion", async () => {
    for (const startedBy of ["directory", "default", "ownFolder", "list"]) {
      const view = copy(base);
      view.session.startedBy = startedBy;
      view.session.start.path = "/synthetic/explicit";
      view.session.start.suggested = "/synthetic/suggested";
      await window.gdlCheck.show(view);
      action("install").click();
      equal(router.current().id, "w2");
      equal(store.state.install.folder, startedBy === "directory" ? "/synthetic/explicit" : "/synthetic/suggested");
    }
  });

  await test("welcome.a_cancelled_location_keeps_the_page_and_its_choice", async () => {
    const calls = [];
    await mounted(welcome, base, { bridge: { call: async (name, args = {}) => {
      calls.push({ name, args }); return { chosen: null, found: null };
    } } }, async host => {
      const before = copy(store.state.ui.locate);
      action("installed", host).click();
      await settled();
      equal(calls, [{ name: "install_locate", args: {} }]);
      equal(router.current().id, "w1");
      equal(store.state.ui.locate, before);
    });
  });

  await test("welcome.a_missing_suggestion_reads_the_default_before_leaving", async () => {
    const view = copy(base);
    view.session.start.suggested = null;
    const calls = [];
    await mounted(welcome, view, { bridge: { call: async name => {
      calls.push(name); return { path: "/synthetic/default" };
    } } }, async host => {
      action("install", host).click();
      await settled();
      equal(calls, ["install_default"]);
      equal(router.current().id, "w2");
      equal(store.state.install.folder, "/synthetic/default");
    });
  });

  await test("welcome.a_refused_chooser_keeps_its_offered_retry", async () => {
    let attempts = 0;
    const failure = { code: "internal", rule: "refused", args: {}, actions: ["retry"], detail: "synthetic chooser refusal" };
    await mounted(welcome, base, { bridge: { call: async () => {
      attempts += 1;
      if (attempts === 1) throw failure;
      return { chosen: null, found: null };
    } } }, async host => {
      action("installed", host).click();
      await settled();
      assert(host.querySelector('[role="alert"]'), "A refused chooser remained silent");
      equal(host.querySelectorAll(".is-sel").length, 1);
      action("w1-error-retry", host).click();
      await settled();
      equal(attempts, 2);
      equal(host.querySelector('[role="alert"]'), null);
      equal(router.current().id, "w1");
    });
  });

  await test("welcome.a_chosen_empty_folder_offers_install_there", async () => {
    const chosen = "/synthetic/<chosen> folder";
    await mounted(welcome, base, { bridge: { call: async () => ({ chosen, found: null }) } }, async host => {
      action("installed", host).click();
      await settled();
      equal(store.state.ui.locate, { chosen, found: null });
      equal(root().querySelector(".gdl-path").textContent, chosen);
      equal(root().querySelector("chosen"), null);
      action("install-there").click();
      equal(router.current().id, "w2");
      equal(store.state.install.folder, chosen);
    });
  });

  await test("welcome.a_found_installation_routes_every_folder_mode", async () => {
    for (const [mode, destination] of [["install", "w1"], ["update", "w5"], ["olderLauncher", "w5"],
      ["launch", "w5"], ["recover", "w13"], ["invalid", "w14"], ["alphaFolder", "w14"]]) {
      const found = { ...copy(base.session.start), path: "/synthetic/found", mode };
      await mounted(welcome, base, { bridge: { call: async () => ({ chosen: found.path, found }) } }, async host => {
        action("installed", host).click();
        await settled();
        equal(router.current().id, destination);
        equal(store.state.folder, found);
      });
    }
  });

  await test("welcome.a_late_location_cannot_replace_the_page_left_behind", async () => {
    let finish;
    await mounted(welcome, base, { bridge: { call: () => new Promise(resolve => { finish = resolve; }) } }, async host => {
      action("installed", host).click();
      router.go("w17");
      const folder = store.state.folder;
      finish({ chosen: "/synthetic/late", found: { ...copy(folder), mode: "recover" } });
      await settled();
      equal(router.current().id, "w17");
      assert(store.state.folder === folder, "A late folder reply replaced the current folder");
    });
  });

  await test("welcome.which_files_lists_only_the_visible_expansions", async () => {
    for (const expansionsShown of [false, true]) {
      const view = copy(states.find(view => view.id === "w1-which-files"));
      view.session.expansionsShown = expansionsShown;
      await window.gdlCheck.show(view);
      const modal = document.getElementById("which-files-dialog");
      assert(modal?.open, "The requested file guidance did not open");
      for (const key of ["gamecube", "never", "read"]) {
        assert(modal.textContent.includes(words(`dialog.which.${key}`)), "A required file rule is missing");
      }
      for (const key of ["n64", "dreamcast"]) {
        equal(modal.textContent.includes(words(`dialog.which.${key}`)), expansionsShown);
      }
      equal(root().querySelectorAll(".is-sel").length, 1);
      assert(modal.contains(document.activeElement), "File guidance did not take safe focus");
      modal.dispatchEvent(new Event("cancel", { cancelable: true }));
      await settled();
      equal(document.querySelector("dialog[open]"), null);
      store.set({ update: { state: "checking" } });
      await settled();
      equal(document.querySelector("dialog[open]"), null);
    }
  });

  await test("welcome.which_files_returns_focus_to_the_trigger", async () => {
    await window.gdlCheck.show(states.find(view => view.id === "w1-details"));
    action("which-files").focus();
    action("which-files").click();
    await settled();
    const modal = document.getElementById("which-files-dialog");
    modal.querySelector(".is-sel").click();
    await settled();
    equal(document.activeElement.dataset.focus, "which-files");
    equal(root().querySelectorAll(".is-sel").length, 1);
  });

  await test("about.metadata_is_optional_and_technical_values_stay_literal", async () => {
    const view = copy(aboutView);
    view.session.launcher.commit = "<commit>";
    view.session.launcher.platform = "linux-x64";
    view.session.launcher.webEngine = "<engine>";
    await window.gdlCheck.show(view);
    const text = root().querySelector("main").textContent;
    for (const expected of ["Built from <commit>", "On Linux", "Web view: <engine>", "Game 1.0.0-beta"]) {
      assert(text.includes(expected), "About lost supplied metadata");
    }
    equal(root().querySelector("commit, engine"), null);
    view.session.launcher.commit = null;
    view.session.launcher.platform = null;
    view.session.launcher.webEngine = null;
    view.folder.inspection.installation = null;
    await window.gdlCheck.show(view);
    const absent = root().querySelector("main").textContent;
    for (const unwanted of ["Built from", "Web view:", "Game 1.0.0-beta", "undefined", "null"]) {
      assert(!absent.includes(unwanted), "About invented absent metadata");
    }
  });

  await test("about.runtime_notices_keep_their_names_and_exact_text", async () => {
    const view = copy(aboutView);
    const notice = { name: "<component>", text: "  <b>literal</b>\n\tsecond line\n" };
    view.licences = [notice];
    await window.gdlCheck.show(view);
    const read = action("read-licence-0");
    equal(read.getAttribute("aria-label"), words("page.w17.readLicence", { name: notice.name }));
    equal(read.getAttribute("aria-expanded"), "false");
    const frame = document.getElementById(read.getAttribute("aria-controls"));
    assert(frame, "The licence control refers to a missing region");
    read.click();
    await settled();
    equal(read.getAttribute("aria-expanded"), "true");
    equal(frame.querySelector(".gdl-tech").textContent, notice.text);
    equal(frame.querySelector("b"), null);
    equal(frame.querySelector(".gdl-tech").getAttribute("aria-label"),
      words("page.w17.licenceText", { name: notice.name }));
    equal(frame.querySelector(".gdl-tech").classList.contains("gdl-tech-scroll"), true);
    read.click();
    equal(read.getAttribute("aria-expanded"), "false");
    equal(root().querySelector("component"), null);
  });

  await test("about.only_an_empty_notice_reply_says_the_file_has_none", async () => {
    for (const licences of [null, []]) {
      await window.gdlCheck.show({ ...copy(aboutView), licences });
      equal(root().querySelector("main").textContent.includes(words("page.w17.noLicences")), Array.isArray(licences));
    }
  });

  await test("about.notices_load_once_without_closing_the_font_being_read", async () => {
    const calls = [];
    let finish;
    await mounted(about, { ...copy(aboutView), licences: null }, {
      bridge: { call: name => {
        calls.push(name); return new Promise(resolve => { finish = resolve; });
      } },
      fetchText: async () => new Response("synthetic font notice", { headers: { "Content-Type": "text/plain" } }),
    }, async host => {
      equal(calls, ["license_texts"]);
      assert(!host.textContent.includes(words("page.w17.noLicences")), "Pending notices were called absent");
      const read = action("read-font-0", host);
      read.click();
      await settled();
      read.focus();
      const frame = document.getElementById(read.getAttribute("aria-controls"));
      finish([]);
      await settled();
      assert(root().textContent.includes(words("page.w17.noLicences")), "An empty reply was not explained");
      assert(read.isConnected && frame.isConnected, "Runtime notices replaced the font being read");
      equal(read.getAttribute("aria-expanded"), "true");
      equal(frame.querySelector(".gdl-tech").textContent, "synthetic font notice");
      assert(document.activeElement === read, "Runtime notices took focus from the font being read");
      store.set({ update: { state: "checking" } });
      await settled();
      equal(calls, ["license_texts"]);
    });
  });

  await test("about.failed_notice_reads_remain_visible_and_are_not_called_empty", async () => {
    const failure = { code: "internal", rule: "refused", args: {}, actions: [], detail: "synthetic notice refusal" };
    await mounted(about, { ...copy(aboutView), licences: null }, { bridge: { call: async () => { throw failure; } } }, async host => {
      await settled();
      assert(host.querySelector('[role="alert"]'), "A failed notice read remained silent");
      assert(!host.textContent.includes(words("page.w17.noLicences")), "A failed read was called empty");
      equal(store.state.licences, null);
    });
  });

  await test("about.late_native_notices_cannot_change_another_page", async () => {
    let finish;
    await mounted(about, { ...copy(aboutView), licences: null }, { bridge: { call: () => new Promise(resolve => { finish = resolve; }) } }, async () => {
      router.go("w1");
      finish([{ name: "late", text: "late synthetic licence" }]);
      await settled();
      equal(router.current().id, "w1");
      equal(store.state.licences, null);
      assert(!root().textContent.includes("late synthetic licence"), "A late notice reached another page");
    });
  });

  await test("about.links_are_fixed_command_ids", async () => {
    const calls = [];
    await mounted(about, aboutView, { bridge: { call: async (name, args) => { calls.push({ name, args }); } } }, async host => {
      action("open-source", host).click();
      action("open-project", host).click();
      await settled();
      equal(calls, [{ name: "open_link", args: { id: "source" } }, { name: "open_link", args: { id: "project" } }]);
    });
  });

  await test("about.a_retried_link_clears_the_refusal_and_restores_its_selected_action", async () => {
    const calls = [];
    const failure = { code: "internal", rule: "refused", args: {}, actions: ["retry"], detail: "synthetic link refusal" };
    await mounted(about, aboutView, { bridge: { call: async (name, args) => {
      calls.push({ name, args });
      if (calls.length === 1) throw failure;
      return null;
    } } }, async host => {
      action("open-source", host).click();
      await settled();
      assert(host.querySelector('[role="alert"]'), "The link refusal was not shown");
      equal(host.querySelectorAll(".is-sel").length, 1);
      action("w17-error-retry", host).click();
      await settled();
      equal(calls, [{ name: "open_link", args: { id: "source" } }, { name: "open_link", args: { id: "source" } }]);
      equal(host.querySelector('[role="alert"]'), null);
      equal(host.querySelectorAll(".is-sel").length, 1);
      equal(action("open-source", host).classList.contains("is-sel"), true);
    });
  });

  await test("about.retried_notices_clear_the_refusal_and_restore_the_selected_action", async () => {
    const calls = [];
    const failure = { code: "internal", rule: "refused", args: {}, actions: ["retry"], detail: "synthetic notice refusal" };
    await mounted(about, { ...copy(aboutView), licences: null }, { bridge: { call: async name => {
      calls.push(name);
      if (calls.length === 1) throw failure;
      return [];
    } } }, async host => {
      await settled();
      assert(host.querySelector('[role="alert"]'), "The notice refusal was not shown");
      equal(host.querySelectorAll(".is-sel").length, 1);
      action("w17-licences-error-retry", host).click();
      await settled();
      equal(calls, ["license_texts", "license_texts"]);
      equal(host.querySelector('[role="alert"]'), null);
      assert(host.textContent.includes(words("page.w17.noLicences")), "The empty retry reply was not explained");
      equal(host.querySelectorAll(".is-sel").length, 1);
      equal(action("open-source", host).classList.contains("is-sel"), true);
    });
  });

  await test("about.font_notices_use_fixed_paths_plain_text_and_named_disclosures", async () => {
    const paths = ["fonts/NOTICE-AuntJudy.txt", "fonts/OFL-MedievalSharp.txt", "fonts/OFL-AlmendraSC-Regular.txt"];
    const names = ["AuntJudy", "MedievalSharp", "Almendra SC"];
    const requested = [];
    const fetchText = async path => {
      requested.push(String(path));
      return new Response("  <notice>\nexact text\n", { headers: { "Content-Type": "text/plain; charset=utf-8" } });
    };
    await mounted(about, aboutView, { fetchText }, async host => {
      for (let index = 0; index < paths.length; index += 1) {
        const read = action(`read-font-${index}`, host);
        equal(read.getAttribute("aria-label"), words(index ? "page.w17.readLicence" : "page.w17.readNotice", { name: names[index] }));
        equal(read.getAttribute("aria-expanded"), "false");
        read.click();
        await settled();
        equal(read.getAttribute("aria-expanded"), "true");
        const frame = document.getElementById(read.getAttribute("aria-controls"));
        equal(frame.querySelector(".gdl-tech").textContent, "  <notice>\nexact text\n");
        equal(frame.querySelector("notice"), null);
      }
      equal(requested, paths);
    });
  });

  await test("about.html_fallbacks_and_failed_font_reads_are_visible_refusals", async () => {
    for (const response of [new Response("<html>fallback</html>", { headers: { "Content-Type": "text/html" } }),
      new Response("missing", { status: 404, headers: { "Content-Type": "text/plain" } })]) {
      await mounted(about, aboutView, { fetchText: async () => response }, async host => {
        action("read-font-0", host).click();
        await settled();
        assert(host.querySelector('[role="alert"]'), "A failed font read remained silent");
        assert(!host.textContent.includes("<html>fallback</html>"), "An HTML fallback was shown as a notice");
      });
    }
  });

  await test("about.leaving_during_a_notice_read_discards_its_reply", async () => {
    let finish;
    await mounted(about, aboutView, { fetchText: () => new Promise(resolve => { finish = resolve; }) }, async host => {
      action("read-font-0", host).click();
      router.go("w1");
      finish(new Response("late synthetic notice", { headers: { "Content-Type": "text/plain" } }));
      await settled();
      equal(router.current().id, "w1");
      assert(!root().textContent.includes("late synthetic notice"), "A stale notice appeared on another page");
    });
  });

  await test("about.back_keeps_an_active_job", async () => {
    const view = states.find(view => view.id === "w3-install");
    await window.gdlCheck.show(view);
    const job = store.state.job;
    action("about").click();
    equal(router.current().id, "w17");
    action("back").click();
    equal(router.current().id, "w3");
    assert(store.state.job === job, "Opening About changed the active job");
  });

  await test("welcome.and_about_ignore_unrelated_job_and_update_changes", async () => {
    for (const view of [base, aboutView]) {
      await window.gdlCheck.show(view);
      const heading = root().querySelector("h1");
      store.set({ update: { state: "checking" }, job: { jobId: "synthetic-job", progress: { done: 3, total: 10 } } });
      await settled();
      assert(root().querySelector("h1") === heading, "Unrelated work replaced the page heading");
    }
  });

  await test("details.copy_uses_the_supplied_error_and_reports_the_synthetic_clipboard", async () => {
    const container = dom.el("div");
    document.body.append(container);
    const calls = [];
    const copied = [];
    const error = { code: "internal", rule: "refused", args: {}, actions: ["copyDetails"], detail: "synthetic error" };
    const text = "  synthetic <diagnostic>\nexact text\n";
    try {
      await store.act("copyDetails", { folder: "/synthetic/game", error, container, isCurrent: () => true,
        bridge: { call: async (name, args) => { calls.push({ name, args }); return { text }; } },
        clipboard: { writeText: async value => { copied.push(value); } } });
      equal(calls, [{ name: "diagnostics_copy", args: { folder: "/synthetic/game", lastError: error } }]);
      equal(copied, [text]);
      assert(container.textContent.includes(words("common.copied")), "Successful copying had no status");
    } finally { container.remove(); }
  });

  await test("details.a_refused_clipboard_selects_exact_text_for_manual_copy", async () => {
    const container = dom.el("div");
    document.body.append(container);
    const text = "  synthetic <diagnostic>\nexact text\n";
    try {
      await store.act("copyDetails", { folder: null, container, isCurrent: () => true,
        bridge: { call: async () => ({ text }) },
        clipboard: { writeText: async () => { throw new Error("synthetic clipboard refusal"); } } });
      const region = container.querySelector(".gdl-tech");
      assert(region, "Clipboard refusal lost the manual copy text");
      equal(region.textContent, text);
      equal(region.getAttribute("aria-label"), words("common.copyText"));
      equal(region.querySelector("diagnostic"), null);
      equal(window.getSelection().toString(), text);
      assert(container.textContent.includes(words("common.copyManually")), "Clipboard refusal had no instruction");
    } finally { window.getSelection().removeAllRanges(); container.remove(); }
  });

  await test("details.a_stale_copy_does_not_read_or_write_the_clipboard", async () => {
    for (const detached of [false, true]) {
      const container = dom.el("div");
      if (!detached) document.body.append(container);
      const calls = [];
      try {
        await store.act("copyDetails", { container, isCurrent: () => detached,
          bridge: { call: async () => { calls.push("diagnostics"); return { text: "synthetic" }; } },
          clipboard: { writeText: async () => { calls.push("clipboard"); } } });
        equal(calls, []);
      } finally { container.remove(); }
    }
    const container = dom.el("div");
    document.body.append(container);
    let finish;
    let current = true;
    const copied = [];
    try {
      const pending = store.act("copyDetails", { container, isCurrent: () => current,
        bridge: { call: () => new Promise(resolve => { finish = resolve; }) },
        clipboard: { writeText: async value => { copied.push(value); } } });
      current = false;
      finish({ text: "late synthetic diagnostics" });
      await pending;
      equal(copied, []);
      equal(container.textContent, "");
    } finally { container.remove(); }
  });
  await window.gdlCheck.show(base);
});
