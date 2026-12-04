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
        equal(store.state.session.paths, ["/synthetic/one.iso", "/synthetic/two.iso"]);
        equal(store.state.session.offered.version, "2.0.0");
        equal(store.state.update.state, "checking");
        equal(order.at(-2), "fonts");
        return null;
      },
    };
    const stop = await main.start({ bridge, loadWords: async () => {}, checking: false,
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
      const stop = await main.start({ bridge, loadWords: async () => {}, waitFonts: async () => {}, checking: false });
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
