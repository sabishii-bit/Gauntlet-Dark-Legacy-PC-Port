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
