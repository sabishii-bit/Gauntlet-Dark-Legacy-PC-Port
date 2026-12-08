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

  /** A posted task drains microtasks without a hidden view's timer throttling. */
  function taskTurn() {
    return new Promise(resolve => {
      const channel = new MessageChannel();
      channel.port1.onmessage = () => {
        channel.port1.close();
        channel.port2.close();
        resolve();
      };
      channel.port2.postMessage(null);
    });
  }

  /** Waits for the text itself because posted tasks do not order announcement timers. */
  function waitForText(node, text) {
    return new Promise((resolve, reject) => {
      let timer;
      const observer = new MutationObserver(check);
      function finish(error) {
        observer.disconnect();
        clearTimeout(timer);
        if (error) reject(error);
        else resolve();
      }
      function check() { if (node.textContent === text) finish(); }
      observer.observe(node, { childList: true, characterData: true, subtree: true });
      timer = setTimeout(() => finish(new Error("The expected text was not published")), PAGE_TEST_WAIT);
      check();
    });
  }

  /** Native range boundaries and text remain observable when hidden views have no rendered selection. */
  function selectionText(start, startOffset = 0, end = start, endOffset = start.childNodes.length) {
    const selection = window.getSelection();
    assert(selection?.rangeCount === 1 && !selection.isCollapsed, "Exactly one nonempty selection is required");
    assert(selection.anchorNode === start && selection.focusNode === end, "The selection moved to other nodes");
    equal([selection.anchorOffset, selection.focusOffset], [startOffset, endOffset]);
    const range = selection.getRangeAt(0);
    assert(range.startContainer === start && range.endContainer === end, "The selected range moved to other nodes");
    equal([range.startOffset, range.endOffset], [startOffset, endOffset]);
    return range.toString();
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
    const started = performance.now();
    const [format, strings, dom] = await Promise.all([
      import(new URL("js/format.js", location.href)),
      import(new URL("js/strings.js", location.href)),
      import(new URL("js/dom.js", location.href)),
    ]);
    const checks = [];
    async function test(id, task) {
      let timer;
      let check;
      try {
        const detail = await Promise.race([
          Promise.resolve().then(task),
          new Promise((_, reject) => {
            timer = setTimeout(() => reject(new Error("The page check timed out")), PAGE_TEST_WAIT);
          }),
        ]);
        check = { id, passed: true, detail: typeof detail === "string" ? detail : "" };
      } catch (error) {
        check = { id, passed: false, detail: String(error) };
      } finally {
        clearTimeout(timer);
      }
      checks.push(check);
      return check;
    }
    await test("harness.task_turn_waits_for_queued_microtasks", async () => {
      const order = [];
      const next = taskTurn().then(() => order.push("task"));
      queueMicrotask(() => {
        order.push("first");
        queueMicrotask(() => order.push("nested"));
      });
      order.push("sync");
      await next;
      equal(order, ["sync", "first", "nested", "task"]);
    });
    await test("harness.text_wait_survives_task_turns_and_unrelated_mutations", async () => {
      const node = document.createElement("span");
      let published = false;
      const pending = waitForText(node, "expected").then(() => { published = true; });
      await taskTurn();
      equal(published, false);
      node.textContent = "not yet expected";
      await taskTurn();
      equal(published, false);
      node.textContent = "expected";
      await pending;
      equal(published, true);
    });
    const context = { test, assert, equal, rejects, format, strings, dom, taskTurn, selectionText, waitForText };
    for (const group of window.gdlPageTestGroups) await group(context);
    await test("page.elapsed_time", () => `${(performance.now() - started).toFixed(1)} ms`);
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
        "A file is already where the launcher must write.");
    });
    await test("strings.every_mismatch_rule_has_its_words", () => {
      // A refused dump says by its rule what did not match, each in a title of its own: the three
      // rules that name a file say which, and the other two print no path, since one carries
      // only a digest and one none.
      const path = "Gauntlet/data/synthetic.bin";
      const titles = new Set([strings.pick("error.dump.hashMismatch.title")]);
      for (const [rule, names] of [["changed", true], ["fingerprintDigest", true], ["fingerprintMissing", true],
        ["fingerprintUnexpected", false], ["hashMismatch", false]]) {
        for (const part of ["title", "body"]) {
          assert(strings.has(`error.dump.hashMismatch.${rule}.${part}`), `${rule} has no ${part}`);
        }
        const title = strings.pick(`error.dump.hashMismatch.${rule}.title`, "error.dump.hashMismatch.title");
        assert(!titles.has(title), `${rule}'s title repeats another's`);
        titles.add(title);
        const body = dom.say(dom.el("span"), [`error.dump.hashMismatch.${rule}.body`,
          "error.dump.hashMismatch.body"], { path: dom.A.path(path) });
        equal(body.textContent.includes(path), names);
        equal(body.querySelector(".gdl-path")?.textContent ?? null, names ? path : null);
      }
    });
    await test("strings.a_phase_falls_back_to_the_shared_key", () => {
      strings.resetMissing();
      equal(strings.pick("phase.update.checkInstalled", "phase.checkInstalled"), "Checking game");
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

window.gdlPageTestGroups.push(async ({ test, equal, assert, strings, dom, selectionText }) => {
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
      reads: state => [state.folder, state.ui.probe],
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
      store.set({ ui: { ...store.state.ui, probe: true } });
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
      const text = "synthetic diagnostic".slice(2, 12);
      equal(selectionText(tech.firstChild, 2, tech.firstChild, 12), text);
      const folder = copy(store.state.folder);
      folder.retryAfterMs = 100;
      await store.refreshFolder(true, { call: async () => folder });
      await tick();
      assert(root().querySelector(".gdl-tech") === tech, "An unchanged retry replaced the technical block");
      equal(selectionText(tech.firstChild, 2, tech.firstChild, 12), text);
      store.set({ ui: { ...store.state.ui, probe: 2 } });
      await tick();
      assert(root().querySelector(".gdl-tech") === tech, "A changed view replaced selected technical text");
      equal(selectionText(tech.firstChild, 2, tech.firstChild, 12), text);
    } finally { window.getSelection().removeAllRanges(); remove(); }
  });

  await test("render.a_hidden_heading_takes_focus_without_a_ring", () => {
    const remove = fixture({ hiddenHeading: true });
    try {
      router.go("render-test", {}, false, true);
      const heading = root().querySelector("h1");
      assert(heading.classList.contains("gdl-sr"), "The fixture's heading is not visually hidden");
      assert(document.activeElement === heading, "Arrival did not focus the hidden heading");
      // A hidden window's frame may hold no focus, and then no heading matches :focus at all, so the
      // rule that takes the engine's ring away is read from the loaded sheets as well.
      const rules = [...document.styleSheets].flatMap(sheet => [...sheet.cssRules]);
      assert(rules.some(rule => rule.selectorText === 'h1[tabindex="-1"]:focus' && rule.style.outlineStyle === "none"),
        "No loaded rule takes the engine's ring from a focused heading");
      if (!heading.matches(":focus")) return "computed outline skipped: the frame has no focus";
      equal(getComputedStyle(heading).outlineStyle, "none");
    } finally { remove(); }
  });

  await test("render.bar_changes_keep_the_pages_nodes", async () => {
    await window.gdlCheck.show(base);
    const heading = root().querySelector("h1");
    const scroller = root().querySelector(".gdl-scroller");
    const bar = root().querySelector("main > .gdl-bar");
    root().querySelector('[data-focus="about"]').focus();
    store.set({ session: { ...store.state.session, launcher: { ...store.state.session.launcher, version: "2.0.0" } } });
    await tick();
    assert(heading === root().querySelector("h1"), "A launcher change replaced the page");
    assert(scroller === root().querySelector(".gdl-scroller"), "A launcher change replaced the scroller");
    assert(bar !== root().querySelector("main > .gdl-bar"), "A launcher change kept the old bar");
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

  await test("shell.the_sheet_carries_every_control", async () => {
    for (const view of states) {
      await window.gdlCheck.show(view);
      const main = root().querySelector(":scope > main");
      assert(main, `${view.id}: the page has no sheet`);
      equal([...root().children].filter(node => node !== main && node.localName !== "dialog")
        .map(node => node.localName), []);
      const bar = main.querySelector(":scope > .gdl-bar");
      assert(bar, `${view.id}: the sheet has no bar`);
      // Under the top roll's fold, before the words.
      assert(bar.previousElementSibling?.classList.contains("gdl-fold"), `${view.id}: the bar is not under the fold`);
      assert(bar.nextElementSibling === main.querySelector(":scope > .gdl-scroller"),
        `${view.id}: the bar does not stand before the words`);
      assert(bar.querySelector('[data-focus="about"]'), `${view.id}: the bar has no About`);
      equal(Boolean(bar.querySelector('[data-focus="back"]')), router.current().head === "back");
      equal(root().querySelectorAll('[data-focus="about"], [data-focus="back"]').length,
        bar.querySelectorAll('[data-focus="about"], [data-focus="back"]').length);
      // Keyboard focus rings a bar control's one floor, which holds all its words.
      for (const control of bar.querySelectorAll(".gdl-bar-link")) {
        const floors = control.querySelectorAll(":scope > .gdl-floor");
        equal(floors.length, 1);
        equal(floors[0].textContent, control.textContent);
      }
    }
  });

  await test("shell.no_wordmark_stamp_or_version_is_drawn", async () => {
    // Every wording is a draft and card.reach is held, so a stamp would show on any page; a version
    // no fixture carries can only come from the launcher's own.
    const version = "97.98.99-synthetic";
    const removed = ["common.wordmark", "common.draft", "common.launcherVersion"];
    const remove = fixture({ held: true });
    // A table that drafts its words and holds one shown, whatever the shipped table's state.
    const table = await (await fetch("strings/en.json")).json();
    const held = [...new Set([...table.meta.held, "card.reach"])];
    try {
      await strings.load(async () => new Response(JSON.stringify({ ...table, meta: { ...table.meta, draft: true, held } }), {
        headers: { "Content-Type": "application/json" },
      }));
      assert(strings.meta.draft && strings.meta.held.includes("card.reach"), "The synthetic table neither drafts nor holds");
      const shown = [];
      for (const view of [...states, { ...base, id: "render-test", page: "render-test" }]) {
        const shownView = copy(view);
        shownView.session.launcher.version = version;
        await window.gdlCheck.show(shownView);
        equal(strings.usedKeys().filter(key => removed.includes(key)), []);
        equal(root().querySelectorAll(".gdl-wordmark, .gdl-draft, .gdl-version").length, 0);
        if (root().textContent.includes(version) !== (router.current().id === "w17")) shown.push(view.id);
      }
      equal(shown, []);
      assert(states.some(view => view.page === "W17"), "No About state shows the version");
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

  await test("render.the_audit_reports_what_is_lit_without_the_pointer", async () => {
    await window.gdlCheck.show(base);
    const bar = await import(new URL("js/components/bar.js", location.href));
    const scroller = root().querySelector(":scope > main > .gdl-scroller");
    const quiet = window.gdlCheck.audit();
    equal([quiet.litGlows, quiet.litLinks, quiet.draglines], [[], [], 0]);
    const glow = root().querySelector('[data-focus="install"] > .gdl-glow:not(.gdl-core)');
    assert(glow, "W1's Install has no glow");
    // A link inside ink words inherits nothing it lights itself with.
    const ink = dom.el("p", { class: "gdl-ink gdl-floor" },
      ["synthetic ", bar.inkLink("common.back", { focus: "audit-link" })]);
    const line = dom.el("span", { class: "gdl-dragline" }, "synthetic");
    scroller.append(ink, line);
    try {
      glow.style.setProperty("opacity", "1");
      let audit = window.gdlCheck.audit();
      equal(audit.litGlows, ["install"]);
      equal(audit.litLinks, []);
      equal(audit.draglines, 1);
      ink.querySelector(".gdl-link").style.setProperty("text-shadow", "var(--haze-sm-core), var(--haze-sm)");
      audit = window.gdlCheck.audit();
      equal(audit.litLinks, ["audit-link"]);
    } finally {
      glow.style.removeProperty("opacity");
      ink.remove();
      line.remove();
    }
  });

  await test("render.dialog_floors_are_audited_against_their_own_sheet", async () => {
    await window.gdlCheck.show(base);
    const dialogs = await import(new URL("js/components/dialog.js", location.href));
    const modal = dialogs.dialog({ id: "audit-dialog", title: "dialog.stop.title", body: "dialog.stop.body",
      safe: "dialog.stop.keep" });
    root().append(modal);
    dialogs.showDialog(modal);
    const sheet = modal.querySelector(".gdl-dialog-scroll");
    const body = sheet.querySelector(".gdl-body");
    body.id = "audit-dialog-body";
    const main = root().querySelector("main");
    const originalRect = main.getBoundingClientRect;
    const originalRange = document.createRange;
    const box = (left, right) => ({ left, right, top: 0, bottom: 100, width: right - left, height: 100 });
    let floorRight = 380;
    main.getBoundingClientRect = () => box(0, 100);
    sheet.getBoundingClientRect = () => box(200, 400);
    modal.getBoundingClientRect = () => box(200, 400);
    body.getBoundingClientRect = () => box(220, floorRight);
    // Synthetic line geometry makes containment mutations meaningful in hidden engines too.
    document.createRange = () => {
      let text;
      return { selectNodeContents: node => { text = node; }, setStart: () => {}, setEnd: () => {},
        getClientRects: () => text?.parentElement === body ? [box(230, 350)] : [] };
    };
    try {
      const before = window.gdlCheck.audit();
      for (const key of ["wordsWithoutFloor", "scrollingFloors", "stackedFloors", "wordsOutsideSheet", "wordsOutsideFloor"]) {
        assert(!before[key].includes(body.id), `The valid dialog failed ${key}`);
      }
      body.classList.remove("gdl-floor");
      assert(window.gdlCheck.audit().wordsWithoutFloor.includes(body.id), "A missing dialog floor was ignored");
      body.classList.add("gdl-floor");
      body.style.setProperty("overflow", "hidden");
      assert(window.gdlCheck.audit().scrollingFloors.includes(body.id), "A clipped dialog floor was ignored");
      body.style.removeProperty("overflow");
      const wrapper = dom.el("div");
      wrapper.style.setProperty("isolation", "isolate");
      body.before(wrapper);
      wrapper.append(body);
      assert(window.gdlCheck.audit().stackedFloors.includes(body.id), "A dialog's intermediate stacking context was ignored");
      wrapper.replaceWith(body);
      floorRight = 240;
      assert(window.gdlCheck.audit().wordsOutsideFloor.includes(body.id), "Text beyond its dialog floor was ignored");
      floorRight = 450;
      assert(window.gdlCheck.audit().wordsOutsideSheet.includes(body.id), "Text beyond its dialog sheet was ignored");
    } finally {
      document.createRange = originalRange;
      main.getBoundingClientRect = originalRect;
      modal.close();
      modal.remove();
    }
  });

  await test("render.page_words_are_audited_against_the_paper", async () => {
    await window.gdlCheck.show(base);
    if (!innerWidth || !innerHeight) return "skipped: no layout";
    const main = root().querySelector(":scope > main");
    const sheet = main.querySelector(":scope > .gdl-art > .gdl-sheet").getBoundingClientRect();
    const box = main.getBoundingClientRect();
    // A word on the scroll's box but past the paper's left edge, half way into the rolls' overhang.
    const word = dom.el("span", { class: "gdl-floor", id: "beside-the-paper" }, "synthetic");
    word.style.setProperty("position", "absolute");
    word.style.setProperty("left", `${(sheet.left - box.left) / 2}px`);
    word.style.setProperty("top", `${sheet.height / 2}px`);
    main.append(word);
    try {
      assert(word.getBoundingClientRect().left >= box.left, "The fixture's word lies outside the scroll");
      assert(window.gdlCheck.audit().wordsOutsideSheet.includes(word.id), "A word beside the paper was ignored");
      word.style.setProperty("left", `${sheet.left - box.left + 20}px`);
      assert(!window.gdlCheck.audit().wordsOutsideSheet.includes(word.id), "A word on the paper was refused");
    } finally { word.remove(); }
  });

  await test("dialog.the_rolls_stand_over_its_veil", async () => {
    await window.gdlCheck.show(base);
    const dialogs = await import(new URL("js/components/dialog.js", location.href));
    const modal = dialogs.dialog({ id: "rolls-dialog", title: "dialog.stop.title", safe: "dialog.stop.keep" });
    const main = root().querySelector(":scope > main");
    const sheet = main.querySelector(":scope > .gdl-art > .gdl-sheet");
    const rolls = main.querySelector(":scope > .gdl-rolls");
    const veil = main.querySelector(":scope > .gdl-veil");
    assert(sheet && rolls && veil, "The sheet's art, rolls or veil is missing");
    equal([...rolls.children].map(node => node.className), ["gdl-lip", "gdl-roll"]);
    equal(rolls.getAttribute("aria-hidden"), "true");
    const layer = node => Number(getComputedStyle(node).zIndex);
    assert(layer(rolls) < 0, "The rolls stand over the words while no dialog is open");
    root().append(modal);
    try {
      dialogs.showDialog(modal);
      // The veil dims the paper; the rolls stay whole above it.
      assert(layer(rolls) > layer(veil), "The veil dims the rolls");
    } finally {
      if (modal.open) modal.close();
      modal.remove();
    }
    assert(layer(rolls) < 0, "The rolls stayed over the words after the dialog closed");
  });

  await test("dialog.its_body_scrolls_inside_its_paper", async () => {
    await window.gdlCheck.show(base);
    const dialogs = await import(new URL("js/components/dialog.js", location.href));
    // More lines than any window holds, so the words must scroll.
    const lines = Array.from({ length: 24 }, () => "dialog.stop.body");
    const modal = dialogs.dialog({ id: "scrolling-dialog", title: "dialog.stop.title", body: lines,
      safe: "dialog.stop.keep", other: "dialog.stop.confirm" });
    const veil = root().querySelector(":scope > main > .gdl-veil");
    assert(veil, "The sheet has no veil");
    equal(veil.getAttribute("aria-hidden"), "true");
    root().append(modal);
    let layout = false;
    try {
      equal(getComputedStyle(veil).display, "none");
      dialogs.showDialog(modal);
      equal(getComputedStyle(veil).display, "block");
      const paper = modal.querySelector(":scope > .gdl-dialog-scroll");
      const words = paper.querySelector(":scope > .gdl-dialog-body");
      assert(words, "The dialog has no body of its own to scroll");
      assert(words.contains(document.getElementById("scrolling-dialog-title")), "The title scrolls apart from the words");
      equal(words.querySelectorAll(".gdl-body").length, lines.length);
      const choices = paper.querySelector(":scope > .gdl-stack, :scope > .gdl-dialog-body > .gdl-stack");
      // A narrow window ends the words with the choices; elsewhere they stay below the words.
      if (matchMedia(router.NARROW_QUERY).matches) {
        assert(choices && words.lastElementChild === choices, "A narrow window's choices do not end the words");
      } else assert(choices && words.nextElementSibling === choices, "The choices do not stay below the words");
      const safe = document.activeElement;
      assert(choices.contains(safe), "The safe choice lost its focus");
      for (const axis of ["overflowX", "overflowY"]) equal(getComputedStyle(modal)[axis], "visible");
      equal(getComputedStyle(words).overflowY, "auto");
      // The page keys read the words while focus stays on a choice outside them.
      const key = (name, options = {}) => {
        const event = new KeyboardEvent("keydown", { key: name, bubbles: true, cancelable: true, ...options });
        safe.dispatchEvent(event);
        return event;
      };
      for (const name of ["PageDown", "PageUp", "End", "Home"]) {
        assert(key(name).defaultPrevented, `${name} did not scroll the dialog's words`);
        assert(document.activeElement === safe, `${name} moved focus from the safe choice`);
      }
      for (const options of [{ ctrlKey: true }, { altKey: true }, { shiftKey: true }]) {
        equal(key("PageDown", options).defaultPrevented, false);
      }
      layout = innerWidth > 0 && innerHeight > 0;
      if (layout) {
        words.scrollTop = 0;
        key("PageDown");
        assert(words.scrollTop > 0, "PageDown did not scroll the words");
        key("PageUp");
        equal(words.scrollTop, 0);
        key("End");
        assert(words.scrollTop >= words.scrollHeight - words.clientHeight - 1, "End did not reach the words' end");
        key("Home");
        equal(words.scrollTop, 0);
        assert(document.activeElement === safe, "Reading the words moved focus");
        // The paper's bottom roll hangs below it, so the dialog is tried rather than measured.
        modal.scrollTop = modal.scrollHeight;
        modal.scrollLeft = modal.scrollWidth;
        equal([modal.scrollTop, modal.scrollLeft], [0, 0]);
        assert(words.scrollHeight > words.clientHeight, "The long words do not scroll inside the paper");
        words.scrollTop = words.scrollHeight;
        assert(words.scrollTop > 0, "The long words cannot be scrolled to");
        const box = words.getBoundingClientRect();
        const sheet = paper.getBoundingClientRect();
        assert(box.left >= sheet.left && box.right <= sheet.right && box.top >= sheet.top && box.bottom <= sheet.bottom,
          "The words scroll outside their paper");
        const audit = window.gdlCheck.audit();
        equal(audit.scrollbarsOffPaper, []);
        equal(audit.sidewaysScroll, []);
      }
    } finally {
      if (modal.open) modal.close();
      modal.remove();
    }
    equal(getComputedStyle(veil).display, "none");
    if (!layout) return "skipped: no layout";
  });

  await test("render.target_probes_name_the_outermost_device_pixels_of_a_44_pixel_square", async () => {
    await window.gdlCheck.show(base);
    const main = root().querySelector("main");
    const target = dom.el("button", { id: "synthetic-target", class: "gdl-floor" }, "synthetic");
    const later = dom.el("div");
    main.append(target);
    const originalPoint = document.elementFromPoint;
    const originalRect = main.getBoundingClientRect;
    const originalRatio = Object.getOwnPropertyDescriptor(window, "devicePixelRatio");
    let size = 44;
    let ratio = 1;
    let cover = null;
    let probes = [];
    const meets = (box, left, top, right, bottom) => left < box.right && right > box.left && top < box.bottom && bottom > box.top;
    main.getBoundingClientRect = () => ({ left: 0, top: 0, right: 100, bottom: 100, width: 100, height: 100 });
    target.getBoundingClientRect = () => ({ left: 0, top: 0, right: size, bottom: size, width: size, height: size });
    target.scrollIntoView = () => {};
    Object.defineProperty(window, "devicePixelRatio", { configurable: true, get: () => ratio });
    // The engines' answer: the device pixel whose corner is the point, floored to their 1/64 grid,
    // under boxes painted later across the target's right and bottom edges.
    document.elementFromPoint = (x, y) => {
      probes.push([x, y]);
      const [left, top] = [x, y].map(value => Math.floor(value * ratio * 64) / 64 / ratio);
      const [right, bottom] = [left + 1 / ratio, top + 1 / ratio];
      if (cover && meets(cover, left, top, right, bottom)) return later;
      if (right > size || bottom > size) return later;
      return meets({ left: 0, top: 0, right: size, bottom: size }, left, top, right, bottom) ? target : null;
    };
    const missed = () => {
      probes = [];
      return window.gdlCheck.audit().missedTargets.includes(target.id);
    };
    try {
      for (ratio of [1, 1.25, 2.25]) {
        assert(!missed(), `A 44-pixel target beside later boxes failed at a device pixel ratio of ${ratio}`);
        const pixel = 1 / ratio;
        assert(probes.some(([x]) => x + pixel <= 44 && x + pixel > 44 - pixel / 2), "The right probe left the last pixel column");
        assert(probes.some(([, y]) => y + pixel <= 44 && y + pixel > 44 - pixel / 2), "The bottom probe left the last pixel row");
        assert(probes.some(([x]) => x >= 0 && x < pixel / 2), "The left probe left the first pixel column");
      }
      ratio = 1;
      size = 43.5;
      assert(missed(), "An undersized target escaped the audit");
      size = 44;
      cover = { left: 43.5, top: 0, right: 44, bottom: 44 };
      assert(missed(), "A target covered along its last pixel column escaped the audit");
      cover = { left: 0, top: 0, right: 44, bottom: 0.5 };
      assert(missed(), "A target covered along its first pixel row escaped the audit");
    } finally {
      document.elementFromPoint = originalPoint;
      main.getBoundingClientRect = originalRect;
      if (originalRatio) Object.defineProperty(window, "devicePixelRatio", originalRatio);
      else delete window.devicePixelRatio;
      target.remove();
    }
  });

  await test("render.adjacent_44_pixel_targets_hold_and_a_shorter_one_fails_in_the_engine", async () => {
    await window.gdlCheck.show(base);
    const scroller = root().querySelector(".gdl-scroller");
    const styled = (node, declarations) => {
      for (const [name, value] of Object.entries(declarations)) node.style.setProperty(name, value);
      return node;
    };
    // A fractional start puts the shared edges between device pixels, as real stacks do.
    const column = styled(dom.el("div"), { display: "flex", "flex-direction": "column", "align-items": "center",
      "margin-top": "0.3px" });
    const control = (id, height) => styled(dom.el("button", { id, type: "button" }, id), { flex: "none",
      width: "120px", height: `${height}px`, margin: "0", padding: "0", border: "0" });
    column.append(control("synthetic-upper", 44), control("synthetic-lower", 44), control("synthetic-short", 43.5));
    scroller.append(column);
    try {
      const audit = window.gdlCheck.audit();
      if (!audit.layout) return "skipped: no layout";
      equal(["synthetic-upper", "synthetic-lower", "synthetic-short"].filter(id => audit.missedTargets.includes(id)),
        ["synthetic-short"]);
    } finally { column.remove(); }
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

  await test("render.a_recovery_attachment_opens_its_progress_or_report_on_recovery", async () => {
    for (const id of ["w13-held", "w13-install-rolled-back"]) {
      const view = copy(states.find(value => value.id === id));
      const started = view.events[0];
      const session = { ...view.session, job: { jobId: started.jobId, kind: "recover", progress: "phase",
        phases: started.phases, phase: null, held: null } };
      const calls = [];
      const bridge = {
        listen: async () => () => {}, channel: onmessage => ({ onmessage }),
        call: async (name, args) => {
          calls.push(name);
          if (name === "session_open") return session;
          if (name === "job_attach") {
            equal(args.jobId, started.jobId);
            for (const event of view.events) args.events.onmessage(event);
            return { attached: true };
          }
          equal(name, "ui_ready");
          return null;
        },
      };
      const stop = await main.start({ bridge, loadWords: async () => {}, waitFonts: async () => {},
        waitMarble: async () => {}, checking: false });
      try {
        equal(router.current().id, "w13");
        assert(root().querySelector(id === "w13-held" ? '[data-focus="w13-stop"]' : '[data-focus="w13-continue"]'),
          "The attached recovery lost its progress or report");
        equal(calls, ["session_open", "job_attach", "ui_ready"]);
      } finally { stop(); await window.gdlCheck.show(base); }
    }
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

window.gdlPageTestGroups.push(async ({ test, equal, assert, dom, taskTurn }) => {
  const [store, router, ipc, recovery] = await Promise.all([
    import(new URL("js/store.js", location.href)),
    import(new URL("js/router.js", location.href)),
    import(new URL("js/ipc.js", location.href)),
    import(new URL("js/pages/w13.js", location.href)),
  ]);
  const states = await ipc.call("selfcheck_states");
  const copy = value => JSON.parse(JSON.stringify(value));
  const fixture = id => copy(states.find(view => view.id === id));
  const root = () => document.getElementById("gdl-root");
  const control = id => root().querySelector(`[data-focus="${id}"]`);
  const words = (key, args = {}) => dom.say(dom.el("span"), key, args).textContent;
  const settled = taskTurn;
  const report = fixture("w13-install-rolled-back");
  const stopped = fixture("w13-stopped");
  const held = fixture("w13-held");
  const done = view => view.events.find(event => event.kind === "finished");
  const plan = { planId: "synthetic-recovery-plan", folder: report.session.start.path,
    phases: held.events[0].phases };
  const problem = { code: "recover.failed", rule: "failed", args: {},
    actions: ["retry", "copyDetails"], detail: "synthetic refusal" };

  /** Runs command continuations without letting a rendered check page start native work. */
  async function controlled(view, answer, task) {
    await window.gdlCheck.show(view);
    router.go("w1");
    const calls = [], routes = [], announcements = [];
    const bridge = { channel: handler => ({ onmessage: handler }),
      call: async (name, args) => { calls.push({ name, args }); return answer(name, args); } };
    const controller = recovery.createController({ bridge, checking: false,
      navigate: (id, params) => routes.push({ id, params }), announce: (...args) => announcements.push(args) });
    try { await task({ controller, calls, routes, bridge, announcements }); }
    finally { controller.dispose(); await window.gdlCheck.show(fixture("w1")); }
  }

  await test("recovery.every_preview_has_words_without_native_work", async () => {
    const before = ipc.calls().length;
    for (const view of states.filter(value => value.page === "W13")) {
      await window.gdlCheck.show(view);
      equal(window.gdlCheck.missingStrings(), []);
      equal(root().querySelector("h1 .gdl-marble").textContent, words("page.w13.title"));
      assert(root().querySelector("main").classList.contains("gdl-sheet-w2-details"), "Recovery lost its reading paper");
      assert(root().querySelector(".gdl-w13"), "Recovery is only a shell");
    }
    equal(ipc.calls().length, before);
  });
  await test("recovery.reports_every_part_and_keeps_names_under_details", async () => {
    const view = fixture("w13-install-finished");
    const result = done(view).result.recovered;
    Object.assign(result, { update: { kind: "rolledBack", kept: ["private-synthetic-note"], launcherRestored: true },
      n64: { kind: "finished" }, dreamcast: { kind: "cleanedUp" }, swept: ["synthetic-swept"], left: ["synthetic-left"] });
    view.recovered = copy(result);
    await window.gdlCheck.show(view);
    for (const [key, args] of [["recovery.install.finished", { version: dom.A.version(result.install.version) }],
      ["recovery.update.rolledBackLauncher", {}], ["recovery.expansion.finished", { expansion: dom.A.value("expansion", "n64") }],
      ["recovery.expansion.cleanedUp", { expansion: dom.A.value("expansion", "dreamcast") }]]) {
      assert(root().textContent.includes(words(key, args)), `Missing ${key}`);
    }
    const technical = document.getElementById("w13-technical");
    assert(technical.hidden, "Recovery names are not under Details");
    for (const name of ["private-synthetic-note", "synthetic-swept", "synthetic-left"]) {
      assert(technical.textContent.includes(name), "An exact name was lost");
      assert(![...root().querySelectorAll("p")].some(node => node.textContent.includes(name)), "A private name leaked into prose");
    }
    control("w13-details").click();
    equal(technical.hidden, false);
    store.set({ folder: { ...store.state.folder, cleanupPending: true } });
    await settled();
    equal(document.getElementById("w13-technical").hidden, false);
    assert(control("w13-continue").classList.contains("is-sel"), "Continue is not selected");
  });
  await test("recovery.a_refused_expansion_has_words_but_no_nested_actions", async () => {
    await window.gdlCheck.show(fixture("w13-expansion-refused"));
    const error = store.state.recovered.n64.error;
    assert(root().textContent.includes(words("recovery.expansion.refused", { expansion: dom.A.value("expansion", "n64") })),
      "The refused expansion is hidden");
    assert(root().textContent.includes(words(`error.${error.code}.title`)), "The refusal lost its reason");
    equal(root().querySelectorAll(".gdl-error").length, 0);
    equal(control("w13-update"), null);
    assert(document.getElementById("w13-technical").textContent.includes(error.detail), "Refusal detail was lost");
  });
  await test("recovery.cleanup_details_and_non_restored_updates_use_their_own_words", async () => {
    const view = fixture("w13-update-rolled-back");
    const result = done(view).result.recovered;
    result.update.launcherRestored = false;
    result.n64 = { kind: "cleanupLeft", detail: "synthetic-cleanup-detail" };
    view.recovered = copy(result);
    await window.gdlCheck.show(view);
    assert(root().textContent.includes(words("recovery.update.rolledBack")), "Rollback wording implies a launcher restore");
    assert(document.getElementById("w13-technical").textContent.includes("synthetic-cleanup-detail"), "Cleanup detail is absent");
  });
  await test("recovery.held_stop_survives_phase_and_resume_events", async () => {
    await window.gdlCheck.show(held);
    const stop = control("w13-stop");
    stop.focus();
    assert(!store.state.job.phase.cancellable, "The fixture must hold an uncancellable phase");
    equal(stop.getAttribute("aria-disabled"), "false");
    store.jobEvent({ kind: "phase", id: "recoverUpdate", cancellable: false, unit: "none" });
    await settled();
    assert(control("w13-stop") === stop && document.activeElement === stop, "A phase replaced the held Stop");
    store.jobEvent({ kind: "resumed" });
    await settled();
    equal(stop.getAttribute("aria-disabled"), "true");
    assert(document.getElementById(stop.getAttribute("aria-describedby")), "Waiting Stop lost its reason");
  });
  await test("recovery.stop_confirmation_survives_progress", async () => {
    await window.gdlCheck.show(held);
    control("w13-stop").click();
    const modal = document.getElementById("w13-stop-dialog");
    assert(modal?.open, "Stop did not ask for confirmation");
    equal(document.activeElement.dataset.focus, "w13-stop-dialog-safe");
    store.jobEvent({ kind: "notice", notice: fixture("w4-probe-failed").events.at(-1).result.notices[0] });
    await settled();
    assert(document.getElementById("w13-stop-dialog") === modal && modal.open, "An event replaced the confirmation");
    modal.querySelector('[data-focus="w13-stop-dialog-safe"]').click();
  });
  await test("recovery.stopped_play_depends_on_the_current_folder", async () => {
    for (const canPlay of [false, true]) {
      const view = copy(stopped);
      view.folder = { ...view.session.start, canPlay };
      await window.gdlCheck.show(view);
      assert(root().textContent.includes(words("page.w13.stopped")), "Stopped outcome is missing");
      assert(control("w13-retry").classList.contains("is-sel"), "Retry is not selected");
      equal(Boolean(control("w13-play")), canPlay);
    }
  });
  await test("recovery.failed_work_keeps_the_native_actions_and_changes", async () => {
    const view = copy(stopped);
    Object.assign(done(view), { outcome: "failed", error: problem, changes: "kept" });
    await window.gdlCheck.show(view);
    assert(control("w13-error-retry").classList.contains("is-sel"), "The first native action is not selected");
    assert(root().textContent.includes(words("changes.kept.recover.failed")), "Failure lost its recovery disposition");
    equal(control("w13-continue"), null);
  });
  await test("recovery.a_pending_diagnostic_read_keeps_its_connected_target", async () => {
    const view = copy(stopped);
    Object.assign(done(view), { outcome: "failed", error: problem, changes: "kept" });
    let finish;
    const calls = [];
    const bridge = { call: (name, args) => {
      calls.push({ name, args });
      return new Promise(resolve => { finish = resolve; });
    } };
    const remove = router.register("recovery-copy-test", { ...recovery,
      render: state => ({ ...recovery.render({ ...state, bridge, checking: true }), id: "recovery-copy-test" }) });
    try {
      await window.gdlCheck.show({ ...view, page: "recovery-copy-test" });
      await settled();
      const button = control("w13-error-copyDetails");
      const target = root().querySelector(".gdl-w13-problems");
      button.click();
      await settled();
      equal(calls, [{ name: "diagnostics_copy", args: { folder: view.session.start.path,
        lastError: { ...problem, changes: "kept" } } }]);
      assert(target.isConnected && control("w13-error-copyDetails") === button,
        "Reading diagnostics detached the copy target");
      // A null synthetic reply exercises the wait without touching the system clipboard.
      finish(null); await settled();
      assert(target.isConnected, "Completing the diagnostic read detached its target");
    } finally { finish?.(null); router.go("w1"); remove(); }
  });
  await test("recovery.start_plans_once_and_buffers_early_events", async () => {
    const view = copy(held);
    view.events = [];
    view.session.job = null;
    let finishStart;
    await controlled(view, (name, args) => {
      if (name === "plan_recover") return plan;
      if (name === "job_start") {
        for (const event of report.events) args.events.onmessage(copy(event));
        return new Promise(resolve => { finishStart = resolve; });
      }
      throw new Error(`Unexpected ${name}`);
    }, async ({ controller, calls, routes }) => {
      controller.start(); controller.start();
      await settled();
      equal(calls.map(call => call.name), ["plan_recover", "job_start"]);
      finishStart({ jobId: report.events[0].jobId });
      await settled();
      equal(store.state.job.finished.outcome, "succeeded");
      equal(store.state.recovered.install.kind, "rolledBack");
      equal(routes, []);
    });
  });
  await test("recovery.leaving_during_planning_never_starts_the_job", async () => {
    let finish;
    await controlled(stopped, () => new Promise(resolve => { finish = resolve; }), async ({ controller, calls }) => {
      const pending = controller.recover();
      controller.dispose(); finish(plan); await pending;
      equal(calls.map(call => call.name), ["plan_recover"]);
    });
  });
  await test("recovery.retry_replaces_the_stopped_job_and_keeps_its_new_report", async () => {
    await controlled(stopped, (name, args) => {
      if (name === "plan_recover") return plan;
      if (name === "job_start") {
        for (const event of report.events) args.events.onmessage(event.kind === "started"
          ? { ...copy(event), jobId: "synthetic-retried-job" } : copy(event));
        return { jobId: "synthetic-retried-job" };
      }
      throw new Error(`Unexpected ${name}`);
    }, async ({ controller, calls, routes }) => {
      await controller.recover();
      equal(calls.map(call => call.name), ["plan_recover", "job_start"]);
      equal(store.state.job.jobId, "synthetic-retried-job");
      equal(store.state.job.finished.outcome, "succeeded");
      equal(store.state.recovered.install.kind, "rolledBack"); equal(routes, []);
    });
  });
  await test("recovery.an_early_cleanup_finish_waits_for_start_to_settle_then_reopens", async () => {
    await controlled(stopped, (name, args) => {
      if (name === "plan_recover") return plan;
      if (name === "folder_open") return { ...report.session.start, mode: "launch" };
      if (name === "job_start") {
        for (const event of report.events) {
          const next = copy(event);
          if (next.kind === "finished") {
            next.result.recovered.install = { kind: "cleanedUp" };
            next.result.recovered.worthTelling = false;
          }
          args.events.onmessage(next);
        }
        return { jobId: report.events[0].jobId };
      }
      throw new Error(`Unexpected ${name}`);
    }, async ({ controller, calls, routes }) => {
      await controller.recover(); await settled(); await settled();
      equal(calls.map(call => call.name), ["plan_recover", "job_start", "folder_open"]);
      equal(routes.map(route => route.id), ["w5"]);
    });
  });
  await test("recovery.an_accepted_channel_keeps_work_finished_while_about_is_open", async () => {
    let finish, channel;
    await controlled(stopped, (name, args) => {
      if (name === "plan_recover") return plan;
      channel = args.events;
      return new Promise(resolve => { finish = resolve; });
    }, async ({ controller, routes }) => {
      const pending = controller.recover(); await settled();
      controller.dispose(); router.go("w17");
      finish({ jobId: report.events[0].jobId }); await pending;
      for (const event of report.events) channel.onmessage(copy(event));
      await settled();
      equal(router.current().id, "w17"); equal(routes, []);
      router.go("w13"); await settled();
      assert(control("w13-continue"), "Returning from About lost the recovery report");
      equal(store.state.job.finished.outcome, "succeeded");
    });
  });
  await test("recovery.folder_refresh_on_either_side_of_finish_keeps_the_report", async () => {
    for (const refreshFirst of [true, false]) {
      const view = copy(held);
      await controlled(view, () => { throw new Error("A report must await Continue"); }, async ({ controller, calls, routes }) => {
        controller.start();
        const refresh = () => store.set({ folder: { ...store.state.folder, mode: "launch" } });
        if (refreshFirst) refresh();
        store.jobEvent(copy(done(report))); controller.sync(store.state.job);
        if (!refreshFirst) refresh();
        controller.sync(store.state.job); await settled();
        equal(calls, []); equal(routes, []);
        equal(store.state.recovered.install.kind, "rolledBack");
      });
    }
  });
  await test("recovery.cleanup_only_reopens_once_and_routes_without_a_loop", async () => {
    const view = copy(report);
    const recovered = done(view).result.recovered;
    recovered.install = { kind: "cleanedUp" }; recovered.worthTelling = false;
    recovered.update = { kind: "cleanupLeft", detail: "synthetic busy backup" };
    view.recovered = copy(recovered);
    await controlled(view, () => ({ ...view.session.start, mode: "launch", cleanupPending: true }),
      async ({ controller, calls, routes }) => {
        controller.start(); controller.sync(store.state.job); await settled(); await settled();
        equal(calls.map(call => call.name), ["folder_open"]);
        equal(routes.map(route => route.id), ["w5"]);
        equal(store.state.job, null);
      });
  });
  await test("recovery.continue_reopens_and_returns_a_rolled_back_install_to_its_folder", async () => {
    await controlled(report, () => ({ ...report.session.start, mode: "install" }), async ({ controller, calls, routes }) => {
      await controller.continue();
      equal(calls, [{ name: "folder_open", args: { path: plan.folder, purpose: "installation" } }]);
      equal(routes.map(route => route.id), ["w2"]);
      equal(store.state.install.folder, plan.folder); equal(store.state.install.plan, null);
    });
  });
  await test("recovery.try_update_reopens_before_returning_to_the_notes", async () => {
    await controlled(fixture("w13-update-rolled-back"), () => ({ ...report.session.start, mode: "launch" }),
      async ({ controller, calls, routes }) => {
        await controller.continue(true);
        equal(calls.map(call => call.name), ["folder_open"]);
        equal(routes.map(route => route.id), ["w8"]);
        equal(store.state.updatePlan, null);
      });
  });
  await test("recovery.a_late_continue_does_not_replace_another_folder", async () => {
    let finish;
    await controlled(report, () => new Promise(resolve => { finish = resolve; }), async ({ controller, routes }) => {
      const pending = controller.continue();
      store.set({ folder: { ...store.state.folder, path: "/synthetic/other" } });
      finish({ ...report.session.start, mode: "install" }); await pending;
      equal(routes, []); equal(store.state.folder.path, "/synthetic/other");
    });
  });
  await test("recovery.a_refused_continue_can_retry_the_read_without_recovering", async () => {
    let attempts = 0;
    await controlled(report, () => {
      if (++attempts === 1) throw problem;
      return { ...report.session.start, mode: "launch" };
    }, async ({ controller, calls, routes }) => {
      await controller.continue(); equal(controller.snapshot().error, problem);
      await controller.action("retry", problem);
      equal(calls.map(call => call.name), ["folder_open", "folder_open"]);
      equal(routes.map(route => route.id), ["w5"]);
    });
  });
  await test("recovery.hand_over_has_no_more_commands_or_actions", async () => {
    const view = fixture("w13-hand-over");
    await window.gdlCheck.show(view);
    assert(root().textContent.includes(words("common.handOver")), "Hand-over is silent");
    equal(root().querySelectorAll(".gdl-w13 button").length, 0);
    await controlled(view, () => { throw new Error("Hand-over must not command anything"); }, async ({ controller, calls, routes }) => {
      controller.start(); await controller.continue(); await controller.recover(); await controller.play();
      await settled(); equal(calls, []); equal(routes, []);
    });
  });
  await test("recovery.a_held_uncancellable_phase_can_stop_and_a_refusal_is_announced", async () => {
    await controlled(held, () => ({ accepted: false }), async ({ controller, calls, announcements }) => {
      await controller.cancel();
      equal(calls.map(call => call.name), ["job_cancel"]);
      assert(announcements.some(([key]) => key === "page.w3.cannotStop"), "Refused Stop was silent");
      equal(store.state.job.finished, null);
    });
  });
  await test("recovery.a_stop_confirmed_after_the_hold_ends_explains_why_it_cannot_stop", async () => {
    await controlled(held, () => { throw new Error("An uncancellable phase received Stop"); },
      async ({ controller, calls, announcements }) => {
        const expected = store.state.job.jobId;
        store.jobEvent({ kind: "resumed" });
        await controller.cancel(expected);
        equal(calls, []);
        equal(announcements, [["page.w3.cannotStop"]]);
      });
  });
  await test("recovery.repeated_cancel_and_play_requests_are_serialized", async () => {
    let finish;
    await controlled(held, () => new Promise(resolve => { finish = resolve; }), async ({ controller, calls }) => {
      const pending = controller.cancel(); await controller.cancel();
      equal(calls.length, 1); finish({ accepted: true }); await pending;
    });
    const playable = copy(stopped); playable.folder = { ...playable.session.start, canPlay: true };
    await controlled(playable, () => new Promise(resolve => { finish = resolve; }), async ({ controller, calls }) => {
      const pending = controller.play(); await controller.play();
      equal(calls.map(call => call.name), ["game_launch"]);
      finish({ state: "idle" }); await pending;
    });
  });
  await test("recovery.a_previous_stop_reply_cannot_control_the_retried_job", async () => {
    for (const refuses of [false, true]) {
      const stops = [];
      await controlled(held, (name, args) => {
        if (name === "plan_recover") return plan;
        if (name === "job_start") {
          for (const event of held.events) args.events.onmessage(event.kind === "started"
            ? { ...copy(event), jobId: "synthetic-new-recovery" } : copy(event));
          return { jobId: "synthetic-new-recovery" };
        }
        if (name === "job_cancel") return new Promise((resolve, reject) => stops.push({ resolve, reject }));
        throw new Error(`Unexpected ${name}`);
      }, async ({ controller, calls, announcements }) => {
        const oldStop = controller.cancel();
        store.jobEvent(copy(done(stopped)));
        await controller.recover();
        const newStop = controller.cancel();
        try {
          equal(calls.filter(call => call.name === "job_cancel").map(call => call.args.jobId),
            [held.events[0].jobId, "synthetic-new-recovery"]);
          if (refuses) stops[0].reject(problem);
          else stops[0].resolve({ accepted: false });
          await oldStop;
          equal(controller.snapshot().error, null);
          assert(!announcements.some(([key]) => key === "page.w3.cannotStop"), "The old Stop spoke for the new job");
          await controller.cancel();
          equal(stops.length, 2);
        } finally { for (const stop of stops) stop.resolve({ accepted: true }); await Promise.all([oldStop, newStop]); }
      });
    }
  });
  await test("recovery.folder_error_actions_use_the_injected_boundary", async () => {
    await controlled(report, () => ({ chosen: "/synthetic/located", found: null }), async ({ controller, calls, routes }) => {
      await controller.action("chooseFolder", { ...problem, actions: ["chooseFolder"] });
      equal(calls.map(call => call.name), ["install_locate"]);
      equal(routes, []);
      equal(controller.snapshot().located, { chosen: "/synthetic/located", found: null });
      equal(store.state.ui.locate, null);
    });
    await controlled(report, () => ({ path: "/synthetic/default" }), async ({ controller, calls, routes }) => {
      await controller.action("useDefaultFolder", { ...problem, actions: ["useDefaultFolder"] });
      equal(calls.map(call => call.name), ["install_default"]);
      equal(routes.map(route => route.id), ["w2"]); equal(store.state.install.folder, "/synthetic/default");
    });
  });
  await test("recovery.an_empty_folder_choice_is_answered_on_the_page", async () => {
    const view = copy(stopped);
    view.folder = { ...view.session.start, canPlay: true };
    const chosen = "/synthetic/<empty> folder";
    const refusal = { code: "game.missing", rule: "gameMissing", args: { executable: "/synthetic/game" },
      actions: ["chooseFolder", "copyDetails"], detail: "the synthetic game was removed" };
    const calls = [], routes = [];
    const bridge = { channel: handler => ({ onmessage: handler }), call: async (name, args) => {
      calls.push({ name, args });
      if (name === "game_launch") throw refusal;
      if (name === "install_locate") return { chosen, found: null };
      throw new Error(`Unexpected ${name}`);
    } };
    await window.gdlCheck.show(view);
    const unregister = router.register("recovery-locate-test", { ...recovery,
      render: context => ({ ...recovery.render({ ...context, checking: true, bridge,
        navigate: (id, params) => routes.push({ id, params }), announce: () => {} }), id: "recovery-locate-test" }) });
    try {
      router.go("recovery-locate-test");
      await settled();
      control("w13-play").click();
      await settled();
      control("w13-control-error-chooseFolder").click();
      await settled();
      equal(calls.map(call => call.name), ["game_launch", "install_locate"]);
      equal(routes, []);
      assert(root().textContent.includes(words("common.locate.none", { folder: dom.A.path(chosen) })),
        "The empty folder choice was not answered on the recovery page");
      assert(control("w13-control-error-chooseFolder"), "The refusal left with its folder choice");
      equal(store.state.ui.locate, null);
      equal(window.gdlCheck.audit().wordsWithoutFloor, []);
      control("w13-install-there").click();
      await settled();
      equal(calls.length, 2);
      equal([store.state.install.folder, store.state.install.status, store.state.install.plan], [chosen, null, null]);
      equal(routes.map(route => route.id), ["w2"]);
    } finally {
      router.go("w1");
      unregister();
      await window.gdlCheck.show(fixture("w1"));
    }
  });
  await test("recovery.about_never_repeats_a_returned_action", async () => {
    await controlled(report, () => ({ chosen: null, found: null }), async ({ controller, bridge, calls }) => {
      const params = { action: "chooseFolder", error: { ...problem, actions: ["chooseFolder"] } };
      controller.start(params); await settled(); controller.dispose();
      const returned = recovery.createController({ bridge, checking: false, navigate: () => {}, announce: () => {} });
      try { returned.start(params); await settled(); equal(calls.map(call => call.name), ["install_locate"]); }
      finally { returned.dispose(); }
    });
  });
  await window.gdlCheck.show(fixture("w1"));
});

window.gdlPageTestGroups.push(async ({ test, equal, assert, dom, taskTurn }) => {
  const [store, router, ipc, ready, home, status, rows] = await Promise.all([
    import(new URL("js/store.js", location.href)),
    import(new URL("js/router.js", location.href)),
    import(new URL("js/ipc.js", location.href)),
    import(new URL("js/pages/w4.js", location.href)),
    import(new URL("js/pages/w5.js", location.href)),
    import(new URL("js/components/status.js", location.href)),
    import(new URL("js/components/rows.js", location.href)),
  ]);
  const states = await ipc.call("selfcheck_states");
  const welcome = states.find(view => view.id === "w1");
  const installed = states.find(view => view.id === "w4-installed");
  const launch = states.find(view => view.id === "w5-launch");
  const copy = value => JSON.parse(JSON.stringify(value));
  const root = () => document.getElementById("gdl-root");
  const action = (id, host = root()) => host.querySelector(`[data-focus="${id}"]`);
  const words = (key, args = {}) => dom.say(dom.el("span"), key, args).textContent;
  const settled = taskTurn;
  const finished = view => view.events?.find(event => event.kind === "finished")?.result;
  const pathOf = view => view.folder?.path ?? view.session.start.path;

  /** Keeps native effects behind synthetic answers while the real page handles clicks. */
  async function mounted(module, view, options, task) {
    await window.gdlCheck.show(view);
    router.go("w1");
    const unregister = router.register("home-actions-test", { ...module,
      render: context => ({ ...module.render({ ...context, checking: true, ...options }), id: "home-actions-test" }) });
    try {
      router.go("home-actions-test");
      await settled();
      await task(root());
    } finally {
      router.go("w1");
      unregister();
      await window.gdlCheck.show(welcome);
    }
  }

  /** Isolates command lifetimes from the router's separate check-mode controller. */
  async function controlled(view, answer, task, options = {}) {
    await window.gdlCheck.show(view);
    router.go("w1");
    const calls = [];
    const routes = [];
    const controller = home.createController({ checking: true,
      bridge: { call: async (name, args) => { calls.push({ name, args }); return answer(name, args); } },
      navigate: (id, params) => routes.push({ id, params }), ...options });
    try { await task({ controller, calls, routes }); }
    finally { controller.dispose(); await window.gdlCheck.show(welcome); }
  }

  await test("home.all_ready_and_home_views_have_words_without_native_work", async () => {
    const before = ipc.calls().length;
    const views = states.filter(view => ["W4", "W5"].includes(view.page));
    equal(views.filter(view => view.page === "W4").length, 8);
    equal(views.filter(view => view.page === "W5").length, 14);
    for (const view of views) {
      await window.gdlCheck.show(view);
      equal(ipc.calls().length, before);
      equal(root().querySelectorAll("h1").length, 1);
      equal(root().querySelectorAll(".is-sel").length, 1);
      assert(action(view.page === "W4" ? "w4-play" : "w5-play").classList.contains("is-sel"),
        `${view.id} lost its selected Play`);
      equal(window.gdlCheck.missingStrings(), []);
      const audit = window.gdlCheck.audit();
      equal(audit.wordsWithoutFloor, []);
      equal(audit.scrollingFloors, []);
      equal(audit.stackedFloors, []);
    }
  });

  await test("ready.the_finished_result_and_after_update_supply_the_version", async () => {
    for (const view of states.filter(value => value.page === "W4")) {
      await window.gdlCheck.show(view);
      const result = finished(view);
      const version = result?.version ?? result?.to ?? view.session.start.inspection.installation.version;
      const key = result?.kind === "installed" ? "page.w4.installed" : "page.w4.updated";
      assert(root().textContent.includes(words(key, { version: dom.A.version(version) })),
        `${view.id} lost its completion sentence`);
      equal(root().querySelector("h1 .gdl-marble").textContent, words("page.w4.title"));
    }
  });

  await test("ready.each_line_marks_what_the_installation_holds_and_no_path_is_shown", async () => {
    for (const view of states.filter(value => value.page === "W4")) {
      await window.gdlCheck.show(view);
      const expected = [words("page.w4.line.game")];
      if (view.session.expansionsShown) for (const card of view.cards) {
        const name = words("page.w4.line.expansion", { expansion: dom.A.value("expansion", card.expansion) });
        expected.push(card.state === "on" ? name : `${name}${words(`card.state.${card.state}.stamp`)}`);
      }
      const lines = [...root().querySelectorAll("#w4-held > .gdl-ready-line")];
      equal(lines.map(line => line.textContent), expected);
      for (const line of lines) equal(line.querySelectorAll("svg.gdl-mark").length, 1);
      // The locations are gone: Ready names what is installed, not where its saves and settings lie.
      equal(root().querySelector(".gdl-rows"), null);
      equal(root().querySelectorAll(".gdl-path").length, 0);
      equal(Boolean(action("w4-automatic")), Boolean(view.folder.automaticUpdates));
      for (const entry of view.notAdded ?? []) {
        const line = document.getElementById(`w4-${entry.expansion}-failed`);
        assert(line.textContent.includes(words("page.w4.notAdded", { expansion: dom.A.value("expansion", entry.expansion) })),
          "An expansion the install could not add is not named");
        assert(line.textContent.includes(words([`error.${entry.error.code}.${entry.error.rule}.title`,
          `error.${entry.error.code}.title`])), "An expansion that was not added lost its reason");
      }
    }
    equal(states.filter(value => value.page === "W4" && value.notAdded).length, 1);
  });

  await test("ready.the_automatic_updates_choice_is_set_from_ready", async () => {
    const calls = [];
    const folder = pathOf(installed);
    const off = { ...copy(installed.folder), automaticUpdates: { on: false, canChange: true } };
    await mounted(ready, installed, { bridge: { call: async (name, args) => {
      calls.push({ name, args });
      return name === "launch_settings_set" ? off : null;
    } } }, async host => {
      equal(action("w4-automatic", host).getAttribute("aria-checked"), "true");
      action("w4-automatic", host).click();
      await settled();
      equal(calls, [{ name: "launch_settings_set", args: { folder, automaticUpdates: false } }]);
      equal(action("w4-automatic").getAttribute("aria-checked"), "false");
    });
  });

  await test("ready.probe_diagnostics_stay_in_distinct_details_disclosures", async () => {
    const view = copy(states.find(value => value.id === "w4-probe-failed"));
    const result = finished(view);
    const notice = result.notices.find(value => value.rule === "probeFailed");
    notice.args.stderrTail = "synthetic <probe> stderr";
    result.notices.push(copy(notice));
    await window.gdlCheck.show(view);
    const controls = [...root().querySelectorAll("button[aria-controls]")];
    equal(controls.length, 2);
    equal(new Set(controls.map(node => node.getAttribute("aria-controls"))).size, 2);
    for (const control of controls) {
      const detail = document.getElementById(control.getAttribute("aria-controls"));
      equal(control.getAttribute("aria-expanded"), "false");
      assert(detail.hidden, "Probe diagnostics were exposed before Details");
      assert(detail.querySelector(".gdl-tech").textContent.includes(notice.args.stderrTail),
        "The probe's stderr was lost");
      equal(detail.querySelector("probe"), null);
      control.click();
      equal(control.getAttribute("aria-expanded"), "true");
      equal(detail.hidden, false);
    }
    equal(root().querySelectorAll("[id]").length,
      new Set([...root().querySelectorAll("[id]")].map(node => node.id)).size);
  });

  await test("ready.folder_actions_use_the_installation_not_the_displayed_subfolder", async () => {
    const calls = [];
    const folder = pathOf(installed);
    await mounted(ready, installed, { bridge: { call: async (name, args) => {
      calls.push({ name, args });
      return name === "game_launch" ? { state: "running", folder, pid: 41, startedAt: "synthetic" } : null;
    } } }, async host => {
      for (const id of ["w4-open-folder", "w4-play"]) {
        action(id, host).click();
        await settled();
      }
      equal(calls, [
        { name: "open_location", args: { kind: "gameFolder", folder } },
        { name: "game_launch", args: { folder } },
      ]);
    });
  });

  await test("ready.a_fresh_install_reopens_once_and_keeps_its_completion", async () => {
    const view = copy(installed);
    const fresh = copy(view.folder);
    view.folder = { ...view.folder, mode: "install", canPlay: false, folders: null };
    view.session.start = copy(view.folder);
    await controlled(view, name => name === "folder_open" ? fresh : null, async ({ controller, calls }) => {
      const result = copy(store.state.job.finished.result);
      equal(controller.snapshot().ready, false);
      await controller.start();
      await controller.start();
      equal(calls, [{ name: "folder_open", args: { path: fresh.path, purpose: "installation" } },
        { name: "expansions_status", args: { folder: fresh.path } }]);
      equal(store.state.folder, fresh);
      equal(store.state.job.finished.result, result);
      equal(controller.snapshot().ready, true);
    }, { ready: true, checking: false, path: fresh.path });
  });

  await test("ready.a_late_refresh_cannot_replace_the_folder_now_shown", async () => {
    let finish;
    await controlled(installed, () => new Promise(resolve => { finish = resolve; }), async ({ controller }) => {
      const pending = controller.start();
      const moved = { ...copy(installed.folder), path: "/synthetic/other" };
      store.set({ folder: moved });
      finish(copy(installed.folder));
      await pending;
      equal(store.state.folder, moved);
    }, { ready: true, checking: false });
  });

  await test("home.status_uses_offers_before_feed_failures_and_ignores_other_folders", () => {
    const folder = copy(launch.folder);
    const base = copy(launch.update);
    const release = copy(states.find(view => view.id === "w5-update-release").update);
    const error = { code: "net.failed", rule: "request", args: {}, actions: [], detail: "synthetic" };
    const cases = [
      [null, "page.w5.status.checking", {}],
      [base, "page.w5.status.upToDate", {}],
      [{ ...base, error }, "page.w5.status.couldNotCheck", {}],
      [{ ...base, error, rateLimitedUntil: "2026-12-01T13:15:00Z" }, "page.w5.status.waitUntil",
        { time: dom.A.clock("2026-12-01T13:15:00Z") }],
      [{ ...release, error, rateLimitedUntil: "2026-12-01T13:15:00Z" }, "page.w5.status.ready",
        { version: dom.A.version(release.offer.version) }],
      [{ ...release, folder: "/synthetic/other" }, "page.w5.status.checking", {}],
    ];
    for (const [update, key, args] of cases) {
      const node = status.status(folder, update);
      assert(node.textContent.includes(words(key, args)), `Status did not choose ${key}`);
      assert(node.getAttribute("aria-label").includes(words("page.w5.status.game", {
        version: dom.A.version(folder.inspection.installation.version),
      })), "The status name lost the installed version");
    }
    equal(Boolean(status.offerFor(folder, { ...release, folder: "/synthetic/other" })), false);
    equal(status.offerFor(folder, release), release.offer);
  });

  await test("home.older_status_is_read_only_even_before_an_update_answer", () => {
    const view = states.find(value => value.id === "w5-older-launcher");
    for (const update of [null, view.update]) {
      let invoked = false;
      const node = status.status(view.folder, update, {
        onCheck: () => { invoked = true; }, onOffer: () => { invoked = true; },
      });
      equal(node.tagName, "SPAN");
      assert(node.textContent.includes(words("page.w5.status.newer")), "An older launcher promised a check");
      node.click();
      equal(invoked, false);
    }
  });

  await test("home.status_selects_see_new_or_an_explicit_check", () => {
    const calls = [];
    const options = { onCheck: () => calls.push("check"), onOffer: () => calls.push("offer") };
    status.status(launch.folder, launch.update, options).click();
    const offered = states.find(view => view.id === "w5-update-offered");
    status.status(offered.folder, offered.update, options).click();
    equal(calls, ["check", "offer"]);
  });

  await test("home.notice_words_keep_each_update_source_and_the_release_size", async () => {
    for (const kind of ["bundled", "release", "offered"]) {
      const view = states.find(value => value.id === `w5-update-${kind}`);
      await window.gdlCheck.show(view);
      const offer = view.update.offer;
      assert(root().textContent.includes(words("page.w5.update.title", { version: dom.A.version(offer.version) })),
        "The available version is missing");
      assert(root().textContent.includes(words(`page.w5.update.${kind}`, {
        size: dom.A.bytes(offer.downloadBytes, view.session.launcher.platform),
      })), "An update notice changed its source or download size");
      equal(action("w5-see-new").classList.contains("is-sel"), false);
    }
  });

  await test("home.only_the_expansion_flag_adds_navigation_and_home_owns_its_bar", async () => {
    for (const id of ["w5-launch", "w5-expansions-hidden"]) {
      const view = states.find(value => value.id === id);
      await window.gdlCheck.show(view);
      const bar = root().querySelector("main > .gdl-bar");
      assert(bar.contains(action("w5-status")), "Home status is outside its bar");
      equal([...bar.querySelector(".gdl-bar-end").children].map(node => node.dataset.focus), ["w5-status", "about"]);
      equal(Boolean(bar.querySelector("nav")), view.session.expansionsShown);
      if (view.session.expansionsShown) equal(bar.querySelectorAll('[aria-current="page"]').length, 1);
      equal(root().querySelector("h1").classList.contains("gdl-sr"), true);
    }
  });

  await test("home.running_play_is_focusable_described_and_never_invokes", async () => {
    const view = states.find(value => value.id === "w5-game-running");
    const calls = [];
    await mounted(home, view, { bridge: { call: async name => calls.push(name) } }, async host => {
      const play = action("w5-play", host);
      equal(play.getAttribute("aria-disabled"), "true");
      equal(play.disabled, false);
      play.focus();
      assert(document.activeElement === play, "Waiting Play was removed from keyboard focus");
      const reasons = play.getAttribute("aria-describedby").split(/\s+/)
        .map(id => document.getElementById(id)?.textContent).join(" ");
      assert(reasons.includes(words("page.w5.gameRunning")), "Waiting Play lost its explanation");
      play.click();
      await settled();
      equal(calls, []);
    });
  });

  await test("home.a_running_game_in_another_folder_also_keeps_play_waiting", async () => {
    for (const [module, original, focus] of [[ready, installed, "w4-play"], [home, launch, "w5-play"]]) {
      const view = copy(original);
      view.game = { ...copy(states.find(value => value.id === "w5-game-running").game),
        folder: "/synthetic/another-installation" };
      view.session.game = copy(view.game);
      const calls = [];
      await mounted(module, view, { bridge: { call: async name => calls.push(name) } }, async host => {
        const play = action(focus, host);
        equal(play.getAttribute("aria-disabled"), "true");
        equal(play.disabled, false);
        play.focus();
        assert(document.activeElement === play, "Another running game's Play left keyboard focus");
        const reasons = play.getAttribute("aria-describedby").split(/\s+/)
          .map(id => document.getElementById(id)?.textContent).join(" ");
        assert(reasons.includes(words("page.w5.gameRunning")), "Another running game has no waiting explanation");
        play.click();
        await settled();
        equal(calls, []);
      });
    }
  });

  await test("home.play_and_folder_commands_keep_the_exact_installation", async () => {
    const calls = [];
    const folder = pathOf(launch);
    await mounted(home, launch, { bridge: { call: async (name, args) => {
      calls.push({ name, args });
      return name === "game_launch" ? { state: "running", folder, pid: 42, startedAt: "synthetic" } : null;
    } } }, async host => {
      for (const id of ["w5-open-folder", "w5-open-saves", "w5-play"]) {
        action(id, host).click();
        await settled();
      }
      equal(calls, [
        { name: "open_location", args: { kind: "gameFolder", folder } },
        { name: "open_location", args: { kind: "saves", folder } },
        { name: "game_launch", args: { folder } },
      ]);
    });
  });

  await test("home.an_installed_launcher_is_offered_only_when_it_stands", async () => {
    for (const present of [true, false]) {
      const view = copy(states.find(value => value.id === "w5-older-launcher"));
      view.folder.installedLauncher = present;
      const calls = [];
      await mounted(home, view, { bridge: { call: async (name, args) => calls.push({ name, args }) } }, async host => {
        equal(Boolean(action("w5-open-installed", host)), present);
        if (present) {
          action("w5-open-installed", host).click();
          await settled();
          equal(calls, [{ name: "open_installed_launcher", args: { folder: pathOf(view) } }]);
        } else equal(calls, []);
      });
    }
  });

  await test("home.missing_saves_omit_the_row_without_making_a_path", async () => {
    for (const [module, original, prefix] of [[ready, installed, "w4"], [home, launch, "w5"]]) {
      const view = copy(original);
      view.folder.folders.saves = null;
      await mounted(module, view, {}, async host => {
        equal(action(`${prefix}-open-saves`, host), null);
        equal([...host.querySelectorAll(".gdl-path")].some(node => node.textContent === "null"), false);
      });
    }
  });

  await test("home.rows_keep_paths_as_text_and_give_each_open_its_own_name", () => {
    const path = "/synthetic/<not-markup> & saves/ä";
    const calls = [];
    const node = rows.rows([
      { key: "page.w5.saves", labelKey: "page.w5.openSaves", kind: "saves", path, focus: "test-saves" },
      { key: "page.w5.folder", labelKey: "page.w5.openFolder", kind: "gameFolder", path: "/synthetic/game", focus: "test-folder" },
    ], { onOpen: kind => calls.push(kind) });
    equal([...node.querySelectorAll(".gdl-path")].map(value => value.textContent), [path, "/synthetic/game"]);
    equal(node.querySelector("not-markup"), null);
    const controls = [...node.querySelectorAll("button")];
    equal(new Set(controls.map(value => value.getAttribute("aria-label"))).size, 2);
    controls.forEach(value => value.click());
    equal(calls, ["saves", "gameFolder"]);
  });

  await test("home.cleanup_and_unsaved_text_size_have_their_neutral_lines", async () => {
    for (const id of ["w5-cleanup-pending", "w5-cleanup-left-again"]) {
      await window.gdlCheck.show(states.find(view => view.id === id));
      assert(root().textContent.includes(words("page.w5.cleanupPending")), "Cleanup left again was hidden");
    }
    await window.gdlCheck.show(states.find(view => view.id === "w5-text-size-not-kept"));
    assert(root().textContent.includes(words("common.textSizeNotKept")), "An unkept text size was hidden");
  });

  await test("home.the_toggle_shows_and_changes_the_setting", async () => {
    const described = box => (box.getAttribute("aria-describedby") ?? "").split(/\s+/).filter(Boolean)
      .map(id => document.getElementById(id)?.textContent);
    for (const id of ["w5-launch", "w5-automatic-off"]) {
      const view = copy(states.find(value => value.id === id));
      const on = view.folder.automaticUpdates.on;
      equal([on, view.folder.automaticUpdates.canChange], [id === "w5-launch", true]);
      const changed = { ...copy(view.folder), automaticUpdates: { on: !on, canChange: true } };
      const calls = [];
      // The change is answered only once the test lets it, so that the page can be seen meanwhile.
      let answer;
      const answered = new Promise(resolve => { answer = resolve; });
      await mounted(home, view, { bridge: { call: async (name, args) => {
        calls.push({ name, args });
        if (name !== "launch_settings_set") return null;
        await answered;
        return copy(changed);
      } } }, async host => {
        const box = action("w5-automatic", host);
        equal([box.tagName, box.getAttribute("role"), box.getAttribute("aria-checked")], ["BUTTON", "checkbox", String(on)]);
        equal([box.getAttribute("aria-disabled"), box.getAttribute("aria-busy")], [null, null]);
        equal(box.textContent, words("page.w5.automatic"));
        equal(described(box), [words("page.w5.automatic.note")]);
        assert(box.closest(".gdl-game-folders"), "The checkbox left Your game");
        equal(box.querySelectorAll(".gdl-toggle-box svg").length, on ? 2 : 1);
        equal(box.classList.contains("is-sel"), false);
        // A second press while the first change is under way asks nothing more: the checkbox
        // shows its change under way meanwhile.
        box.click();
        await settled();
        const busy = action("w5-automatic", host);
        equal(busy.getAttribute("aria-busy"), "true");
        busy.click();
        box.click();
        await settled();
        equal(calls.length, 1);
        answer();
        await settled();
        equal(calls, [{ name: "launch_settings_set", args: { folder: pathOf(view), automaticUpdates: !on } }]);
        equal(store.state.folder.automaticUpdates, changed.automaticUpdates);
        const redrawn = action("w5-automatic", host);
        equal([redrawn.getAttribute("aria-checked"), redrawn.getAttribute("aria-busy")], [String(!on), null]);
        equal(redrawn.querySelectorAll(".gdl-toggle-box svg").length, on ? 1 : 2);
      });
    }
    // The page's own call in a check carries exactly the golden keys.
    await window.gdlCheck.show(launch);
    const before = ipc.calls().length;
    action("w5-automatic").click();
    await settled();
    equal(ipc.calls().slice(before), [{ name: "launch_settings_set", args: { folder: pathOf(launch), automaticUpdates: false } }]);
    equal(action("w5-automatic").getAttribute("aria-checked"), "true");
    await window.gdlCheck.show(welcome);
  });

  await test("home.a_refused_change_keeps_the_setting_and_retries_it", async () => {
    const refusal = { code: "lock.busy", rule: "busy", args: {}, actions: ["retry"], detail: "synthetic busy lock" };
    let refuse = true;
    const changed = { ...copy(launch.folder), automaticUpdates: { on: false, canChange: true } };
    const calls = [];
    await mounted(home, launch, { bridge: { call: async (name, args) => {
      calls.push({ name, args });
      if (refuse) throw refusal;
      return copy(changed);
    } } }, async host => {
      action("w5-automatic", host).click();
      await settled();
      equal(action("w5-automatic", host).getAttribute("aria-checked"), "true");
      assert(host.textContent.includes(words("error.lock.busy.title")), "The refusal was not shown");
      refuse = false;
      action("w5-error-retry", host).click();
      await settled();
      equal(calls.map(call => call.args), [{ folder: pathOf(launch), automaticUpdates: false },
        { folder: pathOf(launch), automaticUpdates: false }]);
      equal(action("w5-automatic", host).getAttribute("aria-checked"), "false");
      equal(action("w5-error-retry", host), null);
    });
  });

  await test("home.a_waiting_or_busy_toggle_refuses_a_click_itself", async () => {
    // The checkbox itself refuses a click while it waits or while a change is under way, whatever
    // the page around it would do with one.
    const { toggle } = await import(new URL("js/components/toggle.js", location.href));
    const asked = [];
    const onChange = on => asked.push(on);
    const host = document.createElement("div");
    document.body.append(host);
    try {
      for (const options of [
        { waiting: true, reasonKey: "page.w5.automatic.locked", onChange },
        { busy: true, onChange },
        { waiting: true, busy: true, checked: true, reasonKey: "page.w5.automatic.locked", onChange },
      ]) {
        host.replaceChildren(toggle("page.w5.automatic", options));
        const box = host.querySelector(".gdl-toggle");
        equal([box.getAttribute("aria-disabled"), box.getAttribute("aria-busy")],
          [options.waiting ? "true" : null, options.busy ? "true" : null]);
        box.click();
        equal(asked, []);
      }
      // One that may change asks for the other setting.
      host.replaceChildren(toggle("page.w5.automatic", { checked: true, onChange }));
      host.querySelector(".gdl-toggle").click();
      equal(asked, [false]);
      // Its box is the marks' own, ticked only when on.
      equal(host.querySelectorAll(".gdl-toggle-box > svg.gdl-mark").length, 2);
      host.replaceChildren(toggle("page.w5.automatic", { onChange }));
      equal(host.querySelectorAll(".gdl-toggle-box > svg.gdl-mark").length, 1);
    } finally {
      host.remove();
    }
  });

  await test("home.a_locked_toggle_says_why_and_never_changes", async () => {
    for (const id of ["w5-automatic-locked", "w5-older-launcher"]) {
      const view = copy(states.find(value => value.id === id));
      equal(view.folder.automaticUpdates.canChange, false);
      const calls = [];
      await mounted(home, view, { bridge: { call: async (name, args) => calls.push({ name, args }) } }, async host => {
        const box = action("w5-automatic", host);
        equal(box.getAttribute("aria-disabled"), "true");
        equal(box.disabled, false);
        equal(box.getAttribute("aria-checked"), String(view.folder.automaticUpdates.on));
        box.focus();
        assert(document.activeElement === box, "A locked checkbox left the keyboard order");
        const reasons = box.getAttribute("aria-describedby").split(/\s+/)
          .map(value => document.getElementById(value)?.textContent);
        equal(reasons, [words("page.w5.automatic.note"), words("page.w5.automatic.locked")]);
        box.click();
        await settled();
        equal(calls, []);
        equal(action("w5-automatic", host).getAttribute("aria-checked"), String(view.folder.automaticUpdates.on));
      });
    }
    // Whatever asks, the controller changes nothing the folder does not let it change.
    await controlled(states.find(value => value.id === "w5-automatic-locked"), () => null, async ({ controller, calls }) => {
      await controller.automatic(false);
      equal(calls, []);
    });
  });

  await test("home.an_installation_without_the_setting_shows_no_toggle", async () => {
    const view = copy(launch);
    view.folder.automaticUpdates = null;
    view.session.start = copy(view.folder);
    await window.gdlCheck.show(view);
    equal(action("w5-automatic"), null);
    equal(root().textContent.includes(words("page.w5.automatic.note")), false);
    await window.gdlCheck.show(welcome);
  });

  await test("home.a_check_forwards_force_and_discards_a_late_other_folder_reply", async () => {
    let finish;
    await controlled(launch, () => new Promise(resolve => { finish = resolve; }), async ({ controller, calls }) => {
      const pending = controller.check(true);
      equal(calls, [{ name: "update_check", args: { folder: pathOf(launch), force: true } }]);
      const old = store.state.update;
      store.set({ folder: { ...copy(launch.folder), path: "/synthetic/other" } });
      finish(copy(states.find(view => view.id === "w5-update-release").update));
      await pending;
      equal(store.state.update, old);
    });
  });

  await test("home.disposal_rejects_late_icon_and_play_replies", async () => {
    const icon = { width: 2, height: 1, rgba: [255, 0, 0, 255, 0, 255, 0, 128] };
    let finish;
    await controlled(launch, () => new Promise(resolve => { finish = resolve; }), async ({ controller, calls }) => {
      const pending = controller.start();
      equal(calls, [{ name: "disc_icon", args: { folder: pathOf(launch) } }]);
      controller.dispose();
      finish(icon);
      await pending;
      equal(controller.snapshot().icon, null);
    }, { checking: false });
    await controlled(launch, () => new Promise(resolve => { finish = resolve; }), async ({ controller }) => {
      const before = copy(store.state.game);
      const pending = controller.play();
      controller.dispose();
      finish({ state: "running", folder: pathOf(launch), pid: 43, startedAt: "synthetic" });
      await pending;
      equal(store.state.game, before);
    });
  });

  await test("home.a_short_lived_game_event_wins_over_its_running_reply", async () => {
    let finish;
    await controlled(launch, () => new Promise(resolve => { finish = resolve; }), async ({ controller }) => {
      const pending = controller.play();
      const game = { state: "running", folder: pathOf(launch), pid: 44, startedAt: "synthetic" };
      const exited = { ...game, state: "exited", exit: { success: false, status: 1, seconds: 1 } };
      store.event("game-state", exited);
      finish(game);
      await pending;
      equal(store.state.game, exited);
    });
  });

  await test("home.a_pending_play_keeps_its_refusal_when_a_folder_is_opened", async () => {
    const failure = { code: "game.startFailed", rule: "start", args: {},
      actions: ["retry", "copyDetails"], detail: "synthetic <start> refusal" };
    let refuse;
    await controlled(launch, name => name === "game_launch"
      ? new Promise((_, reject) => { refuse = reject; }) : null, async ({ controller, calls }) => {
      const pending = controller.play();
      await controller.play();
      await controller.openLocation("saves");
      refuse(failure);
      await pending;
      equal(calls, [
        { name: "game_launch", args: { folder: pathOf(launch) } },
        { name: "open_location", args: { kind: "saves", folder: pathOf(launch) } },
      ]);
      equal(controller.snapshot().error, failure);
      equal(controller.snapshot().pending, false);
    });
  });

  await test("home.a_start_refusal_offers_retry_and_separates_diagnostics", async () => {
    const failure = { code: "game.startFailed", rule: "start", args: {},
      actions: ["retry", "copyDetails"], detail: "synthetic <start> refusal" };
    let attempts = 0;
    await mounted(home, launch, { bridge: { call: async name => {
      assert(name === "game_launch", "A start refusal requested an unrelated native action");
      attempts += 1;
      if (attempts === 1) throw failure;
      return null;
    } } }, async host => {
      action("w5-play", host).click();
      await settled();
      const alert = host.querySelector('[role="alert"]');
      assert(alert, "The start refusal was hidden");
      assert(alert.textContent.includes(words("error.game.startFailed.title")), "The game-start explanation was lost");
      equal(host.querySelectorAll(".is-sel").length, 1);
      assert(action("w5-error-retry", host).classList.contains("is-sel"), "Retry is not the primary failure action");
      const technical = host.querySelector(".gdl-error .gdl-tech");
      equal(technical.textContent, `${failure.code} (${failure.rule})\n${failure.detail}`);
      assert(technical.closest("[hidden]"), "Technical start errors appeared in the main wording");
      equal(host.querySelector(".gdl-error start"), null);
      action("w5-error-retry", host).click();
      await settled();
      equal(attempts, 2);
      equal(host.querySelector('[role="alert"]'), null);
      assert(action("w5-play", host).classList.contains("is-sel"), "A successful retry did not restore Play");
    });
  });

  for (const [module, view, page] of [[ready, installed, "w4"], [home, launch, "w5"]]) {
    for (const outcome of ["cancelled", "found", "empty", "default"]) {
      await test(`${page}.a_launch_refusal_can_choose_a_folder_${outcome}`, async () => {
        const failure = outcome === "default"
          ? { code: "folder.notDirectory", rule: "notDirectory", args: { path: pathOf(view) },
            actions: ["chooseFolder", "useDefaultFolder"], detail: "Synthetic folder refusal" }
          : { code: "game.missing", rule: "gameMissing", args: { executable: "synthetic-game" },
            actions: ["chooseFolder", "copyDetails"], detail: "Synthetic missing executable" };
        const chosen = "/synthetic/chosen";
        const found = { ...copy(launch.folder), path: chosen };
        const calls = [];
        const routes = [];
        await mounted(module, view, { navigate: id => routes.push(id), bridge: { call: async (name, args) => {
          calls.push({ name, args });
          if (name === "game_launch") throw failure;
          if (name === "install_default") return { path: chosen };
          assert(name === "install_locate", "Folder choice called an unrelated command");
          return { chosen: outcome === "cancelled" ? null : chosen, found: outcome === "found" ? found : null };
        } } }, async host => {
          action(`${page}-play`, host).click(); await settled();
          const errorId = `${page}-error`;
          assert(action(`${errorId}-chooseFolder`, host), "Native folder action was omitted");
          action(`${errorId}-${outcome === "default" ? "useDefaultFolder" : "chooseFolder"}`, host).click();
          await settled();
          equal(calls.map(call => call.name), ["game_launch", outcome === "default" ? "install_default" : "install_locate"]);
          if (outcome === "found") {
            equal(store.state.folder, found); equal(routes, ["w5"]);
          } else if (outcome === "default") {
            equal(store.state.install.folder, chosen); equal(store.state.install.status, null);
            equal(store.state.install.plan, null); equal(routes, ["w2"]);
          } else {
            equal(routes, []); equal(store.state.folder.path, pathOf(view));
            assert(host.querySelector(".gdl-error .gdl-tech").textContent.includes(failure.detail),
              "The original refusal disappeared after choosing");
            if (outcome === "empty") {
              assert(host.textContent.includes(words("common.locate.none", { folder: dom.A.path(chosen) })),
                "The empty location was not explained");
              action(`${errorId}-install-there`, host).click(); await settled();
              equal(store.state.install.folder, chosen); equal(routes, ["w2"]);
              equal(calls.length, 2);
            } else equal(action(`${errorId}-install-there`, host), null);
          }
        });
      });
    }
  }

  await test("home.folder_choices_are_single_and_discard_late_answers", async () => {
    for (const name of ["chooseFolder", "useDefaultFolder"]) {
      for (const stale of ["leave", "folder"]) {
        let finish;
        await controlled(launch, () => new Promise(resolve => { finish = resolve; }), async ({ controller, calls, routes }) => {
          const error = { actions: [name] };
          const pending = controller.action(name, error);
          await controller.action(name, error);
          equal(calls.length, 1);
          if (stale === "leave") controller.dispose();
          else store.set({ folder: { ...copy(launch.folder), path: "/synthetic/other" } });
          const before = copy(store.state);
          finish(name === "chooseFolder" ? { chosen: "/synthetic/late", found: copy(launch.folder) }
            : { path: "/synthetic/late" });
          await pending;
          equal(store.state, before); equal(routes, []);
        });
      }
    }
  });

  await test("home.the_optional_icon_keeps_its_rgba_frame_and_fixed_footprint", async () => {
    for (const icon of [null, { width: 2, height: 1, rgba: [255, 0, 0, 255, 0, 255, 0, 128] }]) {
      const calls = [];
      await mounted(home, launch, { checking: false, bridge: { call: async (name, args) => {
        calls.push({ name, args });
        assert(name === "disc_icon", "A kept update answer was checked again");
        return icon;
      } } }, async host => {
        equal(calls, [{ name: "disc_icon", args: { folder: pathOf(launch) } }]);
        const canvas = host.querySelector(".gdl-bar canvas");
        equal(Boolean(canvas), icon !== null);
        if (canvas) {
          equal([canvas.width, canvas.height], [2, 1]);
          equal(canvas.getAttribute("aria-hidden"), "true");
          equal(Array.from(canvas.getContext("2d").getImageData(0, 0, 2, 1).data), icon.rgba);
          equal([getComputedStyle(canvas).width, getComputedStyle(canvas).height], ["32px", "32px"]);
          equal(getComputedStyle(canvas).imageRendering, "pixelated");
        }
      });
    }
  });

  await test("home.forwarded_launchers_refresh_once_without_reopening_the_folder", async () => {
    const offered = copy(states.find(view => view.id === "w5-update-offered").update);
    await controlled(launch, name => name === "update_check" ? offered : null, async ({ controller, calls }) => {
      await controller.start();
      store.event("newer-launcher", { path: "/synthetic/newer-launcher", version: offered.offer.version });
      await settled();
      store.set({});
      await settled();
      // The installation keeps itself up to date, so the launcher file it was offered is planned at once.
      equal(calls, [
        { name: "disc_icon", args: { folder: pathOf(launch) } },
        { name: "update_check", args: { folder: pathOf(launch), force: false } },
        { name: "plan_update", args: { folder: pathOf(launch), from: "offered" } },
      ]);
      equal(store.state.update, offered);
    }, { checking: false });
  });

  await test("home.an_installation_that_updates_itself_applies_the_offer_once_when_the_launcher_starts", async () => {
    const view = states.find(value => value.id === "w5-update-release");
    const folder = pathOf(view);
    const offer = view.update.offer;
    const plan = { planId: "synthetic-update", folder, from: view.update.installed, to: offer.version,
      source: { kind: "release", tag: offer.tag, downloadBytes: offer.downloadBytes }, phases: [] };
    const starting = () => {
      const calls = [];
      return { calls, bridge: { channel: onmessage => ({ onmessage }), call: async (name, args) => {
        calls.push(name === "job_start" ? { name, args: { planId: args.planId } } : { name, args });
        if (name === "plan_update") return copy(plan);
        if (name === "job_start") return { jobId: "synthetic-update-job" };
        return null;
      } } };
    };
    const applied = [
      { name: "disc_icon", args: { folder } },
      { name: "plan_update", args: { folder, from: "auto" } },
      { name: "job_start", args: { planId: "synthetic-update" } },
    ];
    const first = starting();
    await controlled(view, null, async ({ controller, routes }) => {
      assert(view.folder.automaticUpdates.on && view.folder.canChange, "The fixture does not update itself");
      await controller.start();
      equal(first.calls, applied);
      equal(routes, [{ id: "w3", params: undefined }]);
      equal([store.state.job.jobId, store.state.job.kind, store.state.job.from], ["synthetic-update-job", "update", "w8"]);
      // Home opened again in the same run leaves the same offer to What's new.
      store.set({ job: null });
      const again = home.createController({ checking: false, bridge: first.bridge, navigate: () => routes.push("again") });
      try { await again.start(); } finally { again.dispose(); }
      equal(first.calls, [...applied, { name: "disc_icon", args: { folder } }]);
      equal(routes.length, 1);
    }, { checking: false, bridge: first.bridge });
    for (const change of ["off", "locked", "running"]) {
      const quiet = copy(view);
      if (change === "off") quiet.folder.automaticUpdates.on = false;
      if (change === "locked") quiet.folder.canChange = false;
      if (change === "running") quiet.game = quiet.session.game = copy(states.find(value => value.id === "w5-game-running").game);
      quiet.session.start = copy(quiet.folder);
      const held = starting();
      await controlled(quiet, null, async ({ controller, routes }) => {
        await controller.start();
        equal(held.calls, [{ name: "disc_icon", args: { folder } }]);
        equal(routes, []);
        equal(store.state.job, null);
      }, { checking: false, bridge: held.bridge });
    }
  });

  await test("home.a_newer_update_event_wins_over_an_older_check_reply", async () => {
    let finish;
    await controlled(launch, () => new Promise(resolve => { finish = resolve; }), async ({ controller }) => {
      const pending = controller.check(true);
      const offered = copy(states.find(view => view.id === "w5-update-offered").update);
      store.event("update-status", offered);
      finish(copy(launch.update));
      await pending;
      equal(store.state.update, offered);
    });
  });

  await test("home.status_and_notice_reach_update_details_without_starting_a_job", async () => {
    const view = states.find(value => value.id === "w5-update-release");
    const routes = [];
    const calls = [];
    await mounted(home, view, { navigate: id => routes.push(id),
      bridge: { call: async name => calls.push(name) } }, async host => {
      action("w5-status", host).click();
      action("w5-see-new", host).click();
      await settled();
      equal(routes, ["w8", "w8"]);
      equal(calls, []);
    });
    await mounted(home, launch, { bridge: { call: async (name, args) => {
      calls.push({ name, args }); return copy(launch.update);
    } } }, async host => {
      action("w5-status", host).click();
      await settled();
      equal(calls, [{ name: "update_check", args: { folder: pathOf(launch), force: true } }]);
    });
  });

  await test("home.the_initial_folder_waits_for_the_desktops_one_startup_check", async () => {
    const view = copy(launch);
    view.update = null;
    await controlled(view, () => null, async ({ controller, calls }) => {
      await controller.start();
      await controller.start();
      equal(calls, [{ name: "disc_icon", args: { folder: pathOf(view) } }]);
      equal(store.state.update, null);
      store.event("update-status", copy(launch.update));
      await settled();
      equal(calls.length, 1);
      equal(store.state.update, launch.update);
    }, { checking: false });
  });

  await test("home.an_update_answer_for_an_older_installed_version_is_not_reused", () => {
    const folder = copy(launch.folder);
    const update = copy(states.find(view => view.id === "w5-update-release").update);
    folder.inspection.installation.version = "1.0.2";
    equal(Boolean(status.offerFor(folder, update)), false);
    assert(status.status(folder, update).textContent.includes(words("page.w5.status.checking")),
      "The previous installed version still offered its old update");
    const error = copy(states.find(view => view.id === "w5-check-offline").update);
    error.installed = null;
    assert(status.status(folder, error).textContent.includes(words("page.w5.status.couldNotCheck")),
      "A failed check without an installed version lost its explanation");
  });

  await test("home.folder_mode_changes_route_even_when_the_game_remains_playable", async () => {
    for (const [mode, destination] of [["recover", "w13"], ["invalid", "w14"],
      ["install", "w1"], ["otherInstallerFolder", "w14"]]) {
      await controlled(launch, () => null, async ({ controller, routes }) => {
        await controller.start();
        store.set({ folder: { ...copy(launch.folder), mode, canPlay: true } });
        await settled();
        equal(routes.map(value => value.id), [destination]);
      }, { checking: false });
      const folder = { ...copy(installed.folder), mode, canPlay: true };
      await controlled(installed, () => folder, async ({ controller, routes }) => {
        await controller.start();
        equal(routes.map(value => value.id), [destination]);
      }, { ready: true, checking: false });
    }
  });

  await test("home.successful_read_retries_clear_the_refusal_they_retried", async () => {
    const failure = { code: "internal", rule: "refused", args: {}, actions: ["retry"], detail: "synthetic read refusal" };
    const icon = { width: 1, height: 1, rgba: [255, 0, 0, 255] };
    for (const [name, invoke, answer] of [
      ["update_check", controller => controller.check(true), copy(launch.update)],
      ["disc_icon", controller => controller.icon(), icon],
      ["folder_open", controller => controller.refresh(), copy(installed.folder)],
    ]) {
      let attempts = 0;
      await controlled(launch, command => {
        equal(command, name);
        attempts += 1;
        if (attempts === 1) throw failure;
        return answer;
      }, async ({ controller, calls }) => {
        await invoke(controller);
        equal(controller.snapshot().error, failure);
        await controller.action("retry", failure, root());
        equal(attempts, 2);
        equal(calls[1], calls[0]);
        equal(controller.snapshot().error, null);
        if (name === "update_check") equal(store.state.update, answer);
        if (name === "disc_icon") equal(controller.snapshot().icon, icon);
        if (name === "folder_open") {
          equal(store.state.folder, answer);
          equal(controller.snapshot().ready, true);
        }
      }, { ready: name === "folder_open", checking: false });
    }
  });

  await test("home.newer_folder_and_icon_reads_keep_their_answers_and_ignore_old_refusals", async () => {
    for (const [name, invoke, answer, oldAnswer] of [
      ["folder_open", controller => controller.refresh(), { ...copy(launch.folder), cleanupPending: true }, copy(launch.folder)],
      ["disc_icon", controller => controller.icon(), { width: 1, height: 1, rgba: [255, 0, 0, 255] }, null],
    ]) {
      for (const refuseOld of [false, true]) {
        const pending = [];
        await controlled(launch, () => new Promise((resolve, reject) => pending.push({ resolve, reject })),
          async ({ controller, calls }) => {
            const older = invoke(controller);
            const newer = invoke(controller);
            equal(calls.map(call => call.name), [name, name]);
            pending[1].resolve(answer);
            await newer;
            if (refuseOld) pending[0].reject({ code: "internal", rule: "refused", args: {},
              actions: ["retry"], detail: "synthetic superseded read" });
            else pending[0].resolve(oldAnswer);
            await older;
            equal(controller.snapshot().error, null);
            if (name === "folder_open") equal(store.state.folder, answer);
            else equal(controller.snapshot().icon, answer);
          });
      }
    }
  });

  await test("home.a_successful_read_does_not_clear_a_newer_play_refusal", async () => {
    const failure = { code: "game.startFailed", rule: "start", args: {},
      actions: ["retry", "copyDetails"], detail: "synthetic later start refusal" };
    for (const [name, invoke, answer] of [
      ["update_check", controller => controller.check(true), copy(launch.update)],
      ["disc_icon", controller => controller.icon(), null],
      ["folder_open", controller => controller.refresh(), copy(launch.folder)],
    ]) {
      let finish;
      await controlled(launch, command => {
        if (command === "game_launch") throw failure;
        equal(command, name);
        return new Promise(resolve => { finish = resolve; });
      }, async ({ controller }) => {
        const pending = invoke(controller);
        await controller.play();
        equal(controller.snapshot().error, failure);
        finish(answer);
        await pending;
        equal(controller.snapshot().error, failure);
      });
    }
  });
  await window.gdlCheck.show(welcome);
});

window.gdlPageTestGroups.push(async ({ test, equal, assert, dom, format, taskTurn, waitForText }) => {
  const [store, router, ipc, task, progress, phases] = await Promise.all([
    import(new URL("js/store.js", location.href)),
    import(new URL("js/router.js", location.href)),
    import(new URL("js/ipc.js", location.href)),
    import(new URL("js/pages/w3.js", location.href)),
    import(new URL("js/components/progress.js", location.href)),
    import(new URL("js/components/phases.js", location.href)),
  ]);
  const states = await ipc.call("selfcheck_states");
  const welcome = states.find(view => view.id === "w1");
  const install = states.find(view => view.id === "w3-install");
  const copy = value => JSON.parse(JSON.stringify(value));
  const root = () => document.getElementById("gdl-root");
  const control = id => root().querySelector(`[data-focus="${id}"]`);
  const words = (key, args = {}) => dom.say(dom.el("span"), key, args).textContent;
  const settled = taskTurn;
  const bars = host => [host, ...host.querySelectorAll('[role="progressbar"]')]
    .filter(node => node.matches('[role="progressbar"]'))
    .filter(node => !node.closest("[hidden]"));
  const share = host => {
    const value = [host, ...host.querySelectorAll("*")].map(node => node.style.getPropertyValue("--done"))
      .find(value => value !== "");
    return parseFloat(value);
  };

  /** Keeps controller effects inside supplied job views and a synthetic bridge. */
  async function controlled(view, answer, run, options = {}) {
    await window.gdlCheck.show(view);
    const job = copy(store.state.job);
    router.go("w1");
    store.set({ job });
    const calls = [];
    const routes = [];
    const announcements = [];
    const alerts = [];
    const controller = task.createController({ checking: false,
      bridge: { call: async (name, args) => { calls.push({ name, args }); return answer(name, args); } },
      navigate: (id, params) => routes.push({ id, params }),
      announce: (...args) => announcements.push(args), alert: (...args) => alerts.push(args), ...options });
    const sync = patch => {
      store.set({ job: { ...store.state.job, ...patch } });
      return controller.sync(store.state.job);
    };
    try { await run({ controller, calls, routes, announcements, alerts, sync }); }
    finally { controller.dispose(); await window.gdlCheck.show(welcome); }
  }

  /** Exercises dialog and render lifetimes without passing a command to native code. */
  async function rendered(view, answer, run) {
    const calls = [];
    const bridge = { call: async (name, args) => { calls.push({ name, args }); return answer(name, args); } };
    const unregister = router.register("w3-test", { ...task,
      render: context => ({ ...task.render({ ...context, bridge, checking: true }), id: "w3-test" }) });
    try {
      await window.gdlCheck.show(view);
      router.go("w1");
      router.go("w3-test");
      await settled();
      await run(calls);
    } finally {
      router.go("w1");
      unregister();
      await window.gdlCheck.show(welcome);
    }
  }

  await test("task.every_kind_and_held_state_has_its_words_and_semantics", async () => {
    const kinds = new Set();
    const before = ipc.calls().length;
    for (const view of states.filter(value => value.page === "W3")) {
      await window.gdlCheck.show(view);
      const job = store.state.job;
      kinds.add(job.kind);
      equal(root().querySelector("h1 .gdl-marble").textContent, words(`page.w3.title.${job.kind}`));
      equal(root().querySelectorAll("h1").length, 1);
      assert(root().querySelectorAll(".is-sel").length <= 1, `${view.id} has more than one selected action`);
      equal(window.gdlCheck.missingStrings(), []);
      const audit = window.gdlCheck.audit();
      equal(audit.references, []);
      equal(audit.unnamedItems, []);
      equal(audit.wordsWithoutFloor, []);
      if (!job.finished) {
        const list = root().querySelector(".gdl-phases");
        equal(list.tagName, "OL");
        equal(list.getAttribute("role"), "list");
        equal(list.getAttribute("aria-label"), words("page.w3.steps"));
        equal(list.children.length, job.phases.length);
        equal(list.querySelectorAll('[aria-current="step"]').length, 1);
        equal(document.getElementById("w3-phase").textContent,
          words([`phase.${job.kind}.${job.phase.id}`, `phase.${job.phase.id}`]));
      }
    }
    equal([...kinds].sort(), ["install", "recover", "update", "expansionInstall", "expansionRemove",
      "expansionToggle", "expansionAdopt", "verify", "expansionForget"].sort());
    equal(ipc.calls().length, before);
  });

  await test("task.progress_events_preserve_the_page_focus_and_its_nodes", async () => {
    await window.gdlCheck.show(install);
    const heading = root().querySelector("h1");
    const stop = control("w3-stop");
    const list = root().querySelector(".gdl-phases");
    const groove = bars(root())[0];
    const scroller = root().querySelector(".gdl-scroller");
    stop.focus();
    scroller.scrollTop = 17;
    const scrollTop = scroller.scrollTop;
    // A hidden view without layout sets the words in no width, so every count reflows them and the
    // engine moves a scroller that shows nothing; only a scroller with room keeps a reader's place.
    const placed = scroller.clientHeight > 0;
    for (const done of [60, 70, 20]) {
      store.jobEvent({ kind: "progress", done, total: 100, unit: "bytes", item: "synthetic.bin" });
      await settled();
      assert(root().querySelector("h1") === heading, "A progress event rebuilt the heading");
      assert(control("w3-stop") === stop, "A progress event rebuilt Stop");
      assert(root().querySelector(".gdl-phases") === list, "A progress event rebuilt the phase list");
      assert(bars(root())[0] === groove, "A progress event rebuilt the groove");
      assert(document.activeElement === stop, "Progress stole keyboard focus");
      if (placed) equal(scroller.scrollTop, scrollTop);
      equal(share(root()), done);
      equal(Number(groove.getAttribute("aria-valuenow")), done);
      equal(Number(groove.getAttribute("aria-valuemax")), 100);
    }
    if (!placed) return "scroll place skipped: no layout";
  });

  await test("task.overall_progress_drives_the_groove_while_counts_name_the_phase", () => {
    const element = progress.progress({ platform: "windows-x64" });
    progress.updateProgress(element, { unit: "bytes" }, { kind: "progress", done: 1024, total: 4096,
      unit: "bytes", overall: { done: 8192, total: 16384 }, bytesPerSecond: 1024 });
    equal(share(element), 50);
    const groove = bars(element)[0];
    equal(groove.getAttribute("aria-labelledby"), "w3-phase");
    equal(groove.getAttribute("aria-valuemin"), "0");
    equal(Number(groove.getAttribute("aria-valuenow")), 8192);
    equal(Number(groove.getAttribute("aria-valuemax")), 16384);
    assert(groove.getAttribute("aria-valuetext"), "Progress has no readable value");
    assert(element.textContent.includes(words("page.w3.bytes", {
      done: dom.A.bytes(1024, "windows-x64"), total: dom.A.bytes(4096, "windows-x64"),
    })), "Overall weighting replaced the phase's count");
    assert(element.textContent.includes(words("page.w3.rate", { rate: dom.A.bytes(1024, "windows-x64") })),
      "The native transfer rate disappeared");
  });

  await test("task.a_retry_can_move_progress_back_and_an_unknown_total_is_finite", () => {
    const element = progress.progress();
    for (const [done, total, expected] of [[90, 100, 90], [0, 100, 0], [0, 0, 0]]) {
      progress.updateProgress(element, { unit: "bytes" }, { kind: "progress", done, total, unit: "bytes" });
      equal(share(element), expected);
      assert(!element.textContent.includes("NaN"), "An unknown total produced an invalid number");
      assert(!element.textContent.includes("Infinity"), "An unknown total produced an infinite number");
    }
  });

  await test("task.file_counts_keep_their_plural_and_never_invent_a_rate", () => {
    const element = progress.progress();
    for (const total of [1, 2]) {
      progress.updateProgress(element, { unit: "files" }, { kind: "progress", done: 1, total, unit: "files" });
      assert(element.textContent.includes(words("page.w3.files", { done: dom.A.count(1), n: dom.A.count(total) })),
        "A file count lost its plural");
      assert(!element.textContent.includes("a second"), "A file count invented a transfer rate");
    }
  });

  await test("task.a_new_phase_clears_old_counts_and_unitless_work_has_no_groove", async () => {
    await window.gdlCheck.show(install);
    store.jobEvent({ kind: "progress", done: 812345, total: 999999, unit: "bytes", bytesPerSecond: 123456,
      item: "synthetic-old-phase.bin" });
    await settled();
    store.jobEvent({ kind: "phase", id: "publish", unit: "none", cancellable: false });
    await settled();
    equal(bars(root()).length, 0);
    assert(root().textContent.includes(words("page.w3.long")), "Unitless work has no waiting explanation");
    assert(!root().textContent.includes("synthetic-old-phase.bin"), "A phase retained the previous file");
    equal(control("w3-stop").getAttribute("aria-disabled"), "true");
    equal(control("w3-stop").disabled, false);
    const description = control("w3-stop").getAttribute("aria-describedby");
    assert(description && description.split(/\s+/).some(id =>
      document.getElementById(id)?.textContent.includes(words("page.w3.noStop"))), "Stop lost its waiting reason");
    const before = ipc.calls().length;
    control("w3-stop").click();
    await settled();
    equal(root().querySelector("dialog[open]"), null);
    equal(ipc.calls().length, before);
  });

  await test("task.the_current_item_is_shortened_without_becoming_live_text", async () => {
    await window.gdlCheck.show(install);
    const path = "synthetic/" + "long-file-name-".repeat(12) + "ending.bin";
    store.jobEvent({ kind: "progress", done: 1, total: 2, unit: "bytes", item: path });
    await settled();
    const shortened = format.middle(path);
    const line = [...root().querySelectorAll('[aria-hidden="true"]')].find(node => node.textContent === shortened);
    assert(line, "The current file is not a shortened, hidden announcement detail");
    assert(!document.getElementById("gdl-live").textContent.includes(shortened), "A current file was announced");
    equal(line.querySelector("img, script"), null);
  });

  await test("task.phase_marks_distinguish_done_current_and_future_without_colour", () => {
    const views = ["download", "verifyDownload", "stage"].map(id => ({ id, unit: "bytes", cancellable: true }));
    const list = phases.phases("update", views, "verifyDownload");
    equal(list.children.length, 3);
    assert(list.children[0].querySelector("svg"), "A completed phase has no mark");
    equal(list.children[1].getAttribute("aria-current"), "step");
    equal(list.children[1].querySelector("svg"), null);
    equal(list.children[2].getAttribute("aria-current"), null);
    equal(list.children[2].querySelector("svg"), null);
    phases.updatePhases(list, "stage");
    equal(list.children[2].getAttribute("aria-current"), "step");
    phases.updatePhases(list, "stage", true);
    equal(list.querySelectorAll('[aria-current="step"]').length, 0);
    assert([...list.children].every(node => node.querySelector("svg")), "Successful completion left an unfinished phase mark");
  });

  await test("task.holds_enable_stop_even_after_the_phase_commit_point", async () => {
    for (const id of ["w3-hold-game", "w3-hold-lock"]) {
      await window.gdlCheck.show(states.find(view => view.id === "w3-update-swap"));
      const held = copy(states.find(view => view.id === id).events.find(event => event.kind === "hold"));
      store.jobEvent(held);
      await settled();
      assert(root().textContent.includes(words(`hold.${held.resumesWhen}.title`)), "A hold's title disappeared");
      assert(root().textContent.includes(words(`hold.${held.resumesWhen}.body`)), "A hold's explanation disappeared");
      assert(control("w3-stop").getAttribute("aria-disabled") !== "true", "A held job cannot be stopped");
      store.jobEvent({ kind: "resumed" });
      await settled();
      assert(!root().textContent.includes(words(`hold.${held.resumesWhen}.body`)), "Resumed work kept its hold");
      equal(control("w3-stop").getAttribute("aria-disabled"), "true");
    }
  });

  await test("task.notices_accumulate_and_keep_raw_diagnostics_under_details", async () => {
    await window.gdlCheck.show(install);
    for (const rule of ["cleanupLeft", "notRecorded"]) store.jobEvent({ kind: "notice",
      notice: { source: "install", code: "io.failed", rule, args: {}, detail: `synthetic <${rule}>` } });
    await settled();
    equal(root().querySelectorAll(".gdl-notice").length, 2);
    for (const note of root().querySelectorAll(".gdl-notice")) {
      assert(note.querySelector("p").textContent.includes(words("common.note")), "A notice lost its lead-in");
      assert(!note.querySelector("p").textContent.includes("synthetic"), "A diagnostic entered notice prose");
      const details = note.querySelector(".gdl-tech");
      assert(details?.closest("[hidden]"), "A notice exposed its raw diagnostic");
    }
  });

  await test("task.closing_is_a_status_and_does_not_fake_a_finished_job", async () => {
    await window.gdlCheck.show(install);
    store.event("closing", { jobId: store.state.job.jobId });
    await settled();
    assert(root().textContent.includes(words("page.w3.closing")), "Closing has no waiting explanation");
    equal(store.state.job.finished, null);
    equal(control("w3-continue"), null);
    equal(root().querySelector('.gdl-bar [data-focus="back"]'), null);
  });

  await test("task.stop_confirmation_keeps_going_on_escape_and_survives_progress", async () => {
    await window.gdlCheck.show(install);
    const stop = control("w3-stop");
    stop.focus();
    stop.click();
    await settled();
    const modal = document.getElementById("w3-stop-dialog");
    assert(modal?.open, "Stop did not ask for confirmation");
    const safe = modal.querySelector(".is-sel");
    equal(safe.querySelector(".gdl-label").textContent, words("dialog.stop.keep"));
    assert(document.activeElement === safe, "Stop did not focus the safe choice");
    store.jobEvent({ kind: "progress", done: 4, total: 10, unit: "bytes" });
    await settled();
    assert(document.getElementById("w3-stop-dialog") === modal && modal.open, "Progress replaced the Stop dialog");
    assert(document.activeElement === safe, "Progress moved focus off the safe choice");
    const before = ipc.calls().length;
    modal.dispatchEvent(new Event("cancel", { cancelable: true }));
    await settled();
    equal(root().querySelector("dialog[open]"), null);
    equal(ipc.calls().length, before);
    equal(document.activeElement?.dataset.focus, "w3-stop");
  });

  await test("task.the_stop_fixture_opens_its_confirmation_and_escape_dismisses_it_for_redraws", async () => {
    const view = states.find(value => value.id === "w3-stop");
    equal(view.confirm, "stop");
    await window.gdlCheck.show(view);
    const modal = document.getElementById("w3-stop-dialog");
    assert(modal?.open, "The Stop fixture did not open its requested confirmation");
    assert(modal.parentElement === root(), "The Stop dialog is not outside the main sheet");
    const before = ipc.calls().length;
    modal.dispatchEvent(new Event("cancel", { cancelable: true }));
    await settled();
    equal(store.state.confirm, null);
    equal(store.state.ui.dialog, null);
    equal(root().querySelector("dialog[open]"), null);
    const heading = root().querySelector("h1");
    store.event("closing", { jobId: store.state.job.jobId });
    await settled();
    assert(root().querySelector("h1") !== heading, "The regression did not exercise a structural redraw");
    equal(root().querySelector("dialog[open]"), null);
    equal(ipc.calls().length, before);
  });

  await test("task.stopped_work_reports_every_change_value_and_offers_continue", async () => {
    for (const changes of ["none", "rolledBack", "kept"]) {
      const view = copy(states.find(value => value.id === "w3-cancelled"));
      view.events.at(-1).changes = changes;
      await window.gdlCheck.show(view);
      assert(root().textContent.includes(words("page.w3.stopped")), "A stopped job has no outcome");
      assert(root().textContent.includes(words(`changes.${changes}`)), "A stopped job misstated its changes");
      const next = control("w3-continue");
      assert(next?.classList.contains("is-sel"), "Continue is not the stopped job's selected action");
      assert(document.activeElement === next, "Stopped work did not focus its next action");
      equal(control("w3-stop"), null);
      assert(root().querySelector('.gdl-bar [data-focus="back"]'), "Finished work has no Back action");
    }
  });

  await test("task.failure_keeps_offered_actions_before_continue_and_exact_details", async () => {
    const view = copy(states.find(value => value.id === "w3-failed"));
    const error = view.events.at(-1).error;
    error.detail = "synthetic <failure>\nexact detail";
    await window.gdlCheck.show(view);
    const block = root().querySelector(".gdl-error");
    assert(block, "A failed job lost its error block");
    const offered = [...block.querySelectorAll(".gdl-item")].filter(node => !node.hasAttribute("aria-expanded"));
    equal(offered.map(node => node.querySelector(".gdl-label").textContent), error.actions.map(action => words(`action.${action}`)));
    assert(offered[0].classList.contains("is-sel"), "The first offered action is not selected");
    assert(document.activeElement === offered[0], "Failed work did not focus its first action");
    assert(offered.at(-1).compareDocumentPosition(control("w3-continue")) & Node.DOCUMENT_POSITION_FOLLOWING,
      "Continue came before the offered actions");
    equal(block.querySelector(".gdl-tech").textContent, `${error.code} (${error.rule})\n${error.detail}`);
    equal(block.querySelector("failure"), null);
    assert(block.querySelector(".gdl-tech").closest("[hidden]"), "Failure details are not behind Details");
  });

  await test("task.a_fingerprint_refusal_names_the_file", async () => {
    const view = states.find(value => value.id === "w3-install-fingerprint-refused");
    const finished = view.events.at(-1);
    const error = finished.error;
    equal([finished.outcome, finished.changes], ["failed", "rolledBack"]);
    equal([error.code, error.rule], ["dump.hashMismatch", "fingerprintDigest"]);
    const path = error.args.path;
    assert(typeof path === "string" && path.length > 0, "The refusal names no file");
    await window.gdlCheck.show(view);
    const block = root().querySelector(".gdl-error");
    assert(block, "A refused dump lost its error block");
    const line = block.querySelector('[role="alert"]');
    const title = words("error.dump.hashMismatch.fingerprintDigest.title");
    const body = words("error.dump.hashMismatch.fingerprintDigest.body", { path: dom.A.path(path) });
    assert(line.textContent.includes(title), "The refusal does not say a file differs");
    assert(line.textContent.includes(body), "The refusal does not name the file that differs");
    assert(!line.textContent.includes(words("error.dump.hashMismatch.title")),
      "The refusal fell back to the code's own words");
    equal(line.querySelector(".gdl-path")?.textContent, path);
    assert(block.textContent.includes(words(["changes.rolledBack.dump.hashMismatch", "changes.rolledBack"])),
      "The refusal does not say what was left");
    const offered = [...block.querySelectorAll(".gdl-item")].filter(node => !node.hasAttribute("aria-expanded"));
    equal(offered.map(node => node.querySelector(".gdl-label").textContent), [words("action.chooseSource")]);
    equal(block.querySelector(".gdl-tech").textContent, `dump.hashMismatch (fingerprintDigest)\n${error.detail}`);
    equal(window.gdlCheck.missingStrings(), []);
  });

  await test("task.about_and_back_keep_following_the_same_job", async () => {
    await window.gdlCheck.show(install);
    const jobId = store.state.job.jobId;
    router.go("w17");
    await settled();
    store.jobEvent({ kind: "progress", done: 3, total: 4, unit: "bytes", item: "synthetic-later.bin" }, jobId);
    await settled();
    equal(router.current().id, "w17");
    router.back();
    await settled();
    equal(router.current().id, "w3");
    equal(store.state.job.jobId, jobId);
    equal(share(root()), 75);
    assert(root().textContent.includes("synthetic-later.bin"), "Returning from About lost the current file");
  });

  await test("task.the_folder_belongs_to_this_job_and_survives_its_started_replay", async () => {
    await window.gdlCheck.show(install);
    const folder = "C:\\synthetic\\<chosen> installation";
    store.set({ job: { ...store.state.job, folder }, install: { ...store.state.install, folder } });
    store.jobEvent(copy(install.events.find(event => event.kind === "started")));
    store.jobEvent(copy(install.events.find(event => event.kind === "phase")));
    await settled();
    equal(store.state.job.folder, folder);
    assert([...root().querySelectorAll(".gdl-path")].some(node => node.textContent === folder),
      "The job did not show the folder chosen for it");
    assert(![...root().querySelectorAll(".gdl-path")].some(node => node.textContent === install.session.start.path),
      "The startup folder replaced the chosen destination");
    equal(root().querySelector("chosen"), null);
  });

  await test("task.a_reloaded_snapshot_does_not_invent_its_missing_folder", async () => {
    const view = copy(install);
    const started = view.events.find(event => event.kind === "started");
    const phase = view.events.find(event => event.kind === "phase");
    view.session.job = { jobId: started.jobId, kind: started.job, progress: started.progress,
      phases: started.phases, phase: phase.id, held: null };
    view.events = [];
    await window.gdlCheck.show(view);
    equal(root().querySelectorAll(".gdl-path").length, 0);
    equal(store.state.job.jobId, started.jobId);
    assert(!root().textContent.includes("undefined"), "An absent folder appeared as undefined");
  });

  await test("task.only_the_confirmed_stop_requests_cancellation", async () => {
    await rendered(install, async () => ({ accepted: true }), async calls => {
      control("w3-stop").click();
      await settled();
      equal(calls, []);
      const modal = document.getElementById("w3-stop-dialog");
      const confirm = [...modal.querySelectorAll(".gdl-item")]
        .find(node => node.querySelector(".gdl-label")?.textContent === words("dialog.stop.confirm"));
      assert(confirm, "The Stop dialog has no explicit confirmation");
      confirm.click();
      await settled();
      equal(calls, [{ name: "job_cancel", args: { jobId: store.state.job.jobId } }]);
      equal(store.state.job.finished, null);
    });
  });

  await test("task.a_commit_point_reached_during_confirmation_refuses_the_stale_stop", async () => {
    await rendered(install, async () => ({ accepted: true }), async calls => {
      control("w3-stop").click();
      await settled();
      const modal = document.getElementById("w3-stop-dialog");
      const confirm = [...modal.querySelectorAll(".gdl-item")]
        .find(node => node.querySelector(".gdl-label")?.textContent === words("dialog.stop.confirm"));
      store.jobEvent({ kind: "phase", id: "publish", unit: "none", cancellable: false });
      await settled();
      confirm.click();
      await waitForText(document.getElementById("gdl-live"), words("page.w3.cannotStop"));
      equal(calls, []);
      equal(store.state.job.finished, null);
      equal(document.getElementById("gdl-live").textContent, words("page.w3.cannotStop"));
    });
  });

  await test("task.a_refused_cancel_preserves_the_job_and_announces_why", async () => {
    await controlled(install, async () => ({ accepted: false }), async ({ controller, calls, announcements, routes }) => {
      const job = store.state.job;
      await controller.cancel();
      equal(calls, [{ name: "job_cancel", args: { jobId: job.jobId } }]);
      equal(store.state.job, job);
      equal(routes, []);
      assert(announcements.some(([key]) => key === "page.w3.cannotStop"), "Refused cancellation remained silent");
    });
  });

  await test("task.a_cancel_command_error_is_visible_without_finishing_the_job", async () => {
    const error = { code: "internal", rule: "refused", args: {}, actions: ["retry"], detail: "synthetic cancellation error" };
    await controlled(install, async () => { throw error; }, async ({ controller, alerts }) => {
      await controller.cancel();
      equal(store.state.job.finished, null);
      equal(store.state.job.controlError, error);
      equal(alerts.length, 1);
    });
  });

  await test("task.an_accepted_cancel_retry_clears_its_error_before_a_terminal_failure", async () => {
    const refusal = { code: "internal", rule: "refused", args: {}, actions: ["retry"], detail: "synthetic cancel refusal" };
    let attempts = 0;
    await rendered(install, async () => {
      if (++attempts === 1) throw refusal;
      return { accepted: true };
    }, async calls => {
      control("w3-stop").click();
      await settled();
      document.querySelector('[data-focus="w3-stop-dialog-other"]').click();
      await settled();
      equal(store.state.job.controlError, refusal);
      equal(root().querySelectorAll(".gdl-error").length, 1);
      control("w3-control-error-retry").click();
      await settled();
      equal(store.state.job.controlError, null);
      equal(root().querySelectorAll(".gdl-error").length, 0);
      equal(calls.map(call => call.name), ["job_cancel", "job_cancel"]);
      store.jobEvent(copy(states.find(view => view.id === "w3-failed").events.at(-1)));
      await settled();
      equal(root().querySelectorAll(".gdl-error").length, 1);
      equal(root().querySelectorAll(".is-sel").length, 1);
      equal(control("w3-continue").classList.contains("is-sel"), false);
    });
  });

  await test("task.copy_details_for_an_unknown_job_folder_does_not_name_the_startup_folder", async () => {
    const error = copy(states.find(view => view.id === "w3-failed").events.at(-1).error);
    await controlled(install, async () => null, async ({ controller, calls }) => {
      const container = dom.el("div");
      document.body.append(container);
      try { await controller.action("copyDetails", error, container); }
      finally { container.remove(); }
      equal(calls, [{ name: "diagnostics_copy", args: { folder: null, lastError: error } }]);
    });
  });

  await test("task.retrying_failed_details_repeats_the_copy_without_restarting_the_job", async () => {
    const view = states.find(value => value.id === "w3-failed");
    const copyError = { code: "io.failed", rule: "io", args: {}, actions: ["retry"], detail: "synthetic copy refusal" };
    let attempts = 0;
    await controlled(view, async () => {
      if (++attempts === 1) throw copyError;
      return null;
    }, async ({ controller, calls, routes }) => {
      const ended = store.state.job.finished;
      const container = dom.el("div");
      document.body.append(container);
      try {
        await controller.action("copyDetails", ended.error, container);
        equal(store.state.job.controlError, copyError);
        await controller.action("retry", copyError, container);
        equal(calls.map(call => call.name), ["diagnostics_copy", "diagnostics_copy"]);
        equal(routes, []);
        equal(store.state.job.finished, ended);
        equal(store.state.job.controlError, null);
      } finally { container.remove(); }
    });
    await window.gdlCheck.show(view);
    store.set({ job: { ...store.state.job, controlError: copyError } });
    await settled();
    equal(root().querySelectorAll(".gdl-error").length, 2);
    equal(root().querySelectorAll(".is-sel").length, 1);
    assert(root().textContent.includes(words("changes.rolledBack")), "An action refusal hid the job's disposition");
  });

  await test("task.a_late_cancel_reply_cannot_change_finished_or_replaced_work", async () => {
    for (const replacement of [false, true]) {
      let finish;
      await controlled(install, () => new Promise(resolve => { finish = resolve; }),
        async ({ controller, announcements, routes }) => {
          const pending = controller.cancel();
          const job = { ...store.state.job, ...(replacement ? { jobId: "replacement-job" }
            : { finished: { kind: "finished", outcome: "cancelled", changes: "kept" } }) };
          store.set({ job });
          finish({ accepted: false });
          await pending;
          equal(store.state.job, job);
          equal(announcements, []);
          equal(routes, []);
        });
    }
  });

  await test("task.continue_returns_to_the_page_that_requested_the_work", async () => {
    for (const from of ["w2", "w8", "w6", "w7"]) {
      for (const id of ["w3-cancelled", "w3-failed"]) {
        await controlled(states.find(view => view.id === id), async () => null,
          async ({ controller, routes, calls }) => {
            store.set({ job: { ...store.state.job, from } });
            await controller.continue();
            equal(routes, [{ id: from, params: {} }]);
            equal(calls, []);
          });
      }
    }
  });

  await test("task.offered_error_actions_keep_their_intent_on_the_return_to_the_origin", async () => {
    for (const from of ["w2", "w8", "w6", "w7"]) {
      for (const action of ["retry", "chooseSource", "chooseFolder"]) {
        const view = copy(states.find(value => value.id === "w3-failed"));
        const error = view.events.at(-1).error;
        error.actions = [action];
        await controlled(view, async () => null, async ({ controller, routes, calls }) => {
          store.set({ job: { ...store.state.job, from } });
          await controller.action(action, error);
          equal(routes, [{ id: from, params: { action, error } }]);
          equal(calls, []);
        });
      }
    }
  });

  await test("task.success_hands_its_result_to_the_next_page_once", async () => {
    for (const id of ["w4-installed", "w4-updated", "w13-install-finished"]) {
      const finished = copy(states.find(view => view.id === id).events.find(event => event.kind === "finished"));
      await controlled(install, async () => null, async ({ sync, routes }) => {
        await sync({ finished });
        await sync({ finished });
        equal(routes.map(route => route.id), [id.startsWith("w13") ? "w13" : "w4"]);
        equal(store.state.result, finished.result);
      });
    }
  });

  await test("task.an_install_goes_on_to_its_automatic_choice_and_each_dump_without_leaving_the_scroll", async () => {
    const finished = copy(states.find(view => view.id === "w4-installed").events.find(event => event.kind === "finished"));
    const fits = copy(states.find(view => view.id === "w7-fits").expansionPlan);
    const short = copy(states.find(view => view.id === "w7-short").expansionPlan);
    const folder = "/synthetic/installed";
    const calls = [];
    let refusals = 2;
    const bridge = { channel: onmessage => ({ onmessage }), call: async (name, args) => {
      calls.push({ name, args: name === "job_start" ? { planId: args.planId } : args });
      if (name === "launch_settings_set") return null;
      if (name === "plan_expansion") return args.platform === "n64" ? short
        : { ...fits, expansion: "dreamcast", planId: "synthetic-dreamcast" };
      assert(name === "job_start", `What follows an install started ${name}`);
      // The install's own job still holds the window's place for a moment after its end.
      if (refusals-- > 0) throw { code: "internal", rule: "jobRunning", args: {}, actions: [], detail: "synthetic" };
      return { jobId: "synthetic-next" };
    } };
    await controlled(install, null, async ({ sync, routes }) => {
      store.set({ install: { ...store.state.install, follow: { jobId: store.state.job.jobId, folder, automatic: false,
        queue: [{ slot: "n64", path: "/synthetic/legends.z64" }, { slot: "dreamcast", path: "/synthetic/legends.gdi" }],
        failures: {}, result: null, reading: null } } });
      await sync({ finished });
      const deadline = performance.now() + 5000;
      while (store.state.job.jobId !== "synthetic-next" && performance.now() < deadline) {
        await new Promise(resolve => { setTimeout(resolve, 20); });
      }
      equal(calls, [
        { name: "launch_settings_set", args: { folder, automaticUpdates: false } },
        { name: "plan_expansion", args: { folder, platform: "n64", source: "/synthetic/legends.z64" } },
        { name: "plan_expansion", args: { folder, platform: "dreamcast", source: "/synthetic/legends.gdi" } },
        { name: "job_start", args: { planId: "synthetic-dreamcast" } },
        { name: "job_start", args: { planId: "synthetic-dreamcast" } },
        { name: "job_start", args: { planId: "synthetic-dreamcast" } },
      ]);
      equal(routes, []);
      const job = store.state.job;
      equal([job.jobId, job.kind, job.from, job.folder, job.finished], ["synthetic-next", "expansionInstall", "w4", folder, null]);
      const follow = store.state.install.follow;
      equal([follow.jobId, follow.active, follow.queue, follow.automatic, follow.reading],
        ["synthetic-next", "dreamcast", [], null, null]);
      equal(follow.result, finished.result);
      // An expansion with no room is kept for Ready to say and stops neither the other nor the game.
      equal(Object.keys(follow.failures), ["n64"]);
      equal(follow.failures.n64.code, "space.insufficient");
    }, { bridge });
  });

  await test("task.an_expansion_that_followed_an_install_ends_at_ready_whatever_became_of_it", async () => {
    const view = states.find(value => value.id === "w3-expansion-install");
    const card = copy(states.find(value => value.id === "w6-on").cards[1]);
    const added = { kind: "finished", outcome: "succeeded", changes: "committed",
      result: { kind: "expansionInstalled", expansion: "dreamcast", change: "add", tree: "extracted", card, notices: [] } };
    const refused = copy(states.find(value => value.id === "w3-failed").events.find(event => event.kind === "finished"));
    const stopped = { kind: "finished", outcome: "cancelled", changes: "rolledBack" };
    for (const finished of [added, refused, stopped]) {
      await controlled(view, () => { throw new Error("The last expansion started more work"); },
        async ({ controller, sync, routes }) => {
          const queue = finished === stopped ? [{ slot: "n64", path: "/synthetic/never-read.z64" }] : [];
          store.set({ install: { ...store.state.install, follow: { jobId: store.state.job.jobId, folder: "/synthetic/installed",
            automatic: null, queue, failures: {}, result: { kind: "installed" }, reading: null, active: "dreamcast" } } });
          await sync({ finished });
          await settled();
          if (finished === added) {
            equal(routes.map(route => route.id), ["w4"]);
            equal(store.state.install.follow.failures, {});
            return;
          }
          // A failed or stopped expansion waits on its scroll; Continue then goes on, never back to its dump.
          equal(routes, []);
          equal(Object.keys(store.state.install.follow.failures), ["dreamcast"]);
          equal(store.state.install.follow.queue, []);
          controller.continue();
          await settled();
          equal(routes.map(route => route.id), ["w4"]);
        });
    }
  });

  await test("task.a_dump_read_after_the_install_is_said_on_the_scroll_and_its_failure_offers_no_return", async () => {
    const finished = copy(states.find(view => view.id === "w4-installed").events.find(event => event.kind === "finished"));
    await rendered(install, async () => null, async () => {
      const follow = { jobId: store.state.job.jobId, folder: "/synthetic/installed", automatic: null, queue: [],
        failures: {}, result: finished.result, reading: "n64" };
      store.set({ job: { ...store.state.job, finished }, install: { ...store.state.install, follow } });
      await settled();
      equal(document.getElementById("w3-reading").textContent, words("page.w7.reading"));
      store.set({ install: { ...store.state.install, follow: { ...follow, reading: null } } });
      await settled();
      equal(document.getElementById("w3-reading"), null);
    });
    const failed = states.find(view => view.id === "w3-failed");
    await rendered(failed, async () => null, async () => {
      const error = store.state.job.finished.error;
      assert(error.actions.includes("retry"), "The fixture offers no return to its page");
      assert(root().querySelector('[data-focus="w3-error-retry"]'), "A failure of its own page lost its return");
      store.set({ install: { ...store.state.install, follow: { jobId: store.state.job.jobId, folder: "/synthetic/installed",
        automatic: null, queue: [], failures: {}, result: null, reading: null, active: "n64" } } });
      await settled();
      equal(root().querySelector('[data-focus="w3-error-retry"]'), null);
      assert(root().querySelector('[data-focus="w3-continue"]'), "A followed expansion's failure cannot go on");
    });
  });

  await test("task.expansion_results_keep_the_returned_card_and_the_other_expansion", async () => {
    const oldCards = copy(states.find(view => view.id === "w6-on").cards);
    const card = { ...oldCards[0], state: "off", trees: ["extracted.off"], used: null };
    const kinds = ["expansionInstalled", "expansionRemoved", "expansionSwitched", "expansionChecked", "expansionRecorded"];
    for (const kind of kinds) {
      const result = { kind, expansion: "n64", card, notices: [], change: "installed", tree: "extracted.off",
        retired: [], kept: [], renamed: true, checked: { tree: "extracted.off", intact: true,
          checkedFiles: 1, checkedBytes: 1, damage: [], damageCount: 0, extra: [], extraCount: 0,
          pinsHold: null, recorded: true } };
      await controlled(states.find(view => view.id === "w3-expansion-install"), async () => null, async ({ sync, routes }) => {
        store.set({ cards: oldCards });
        await sync({ finished: { kind: "finished", outcome: "succeeded", changes: "committed", result } });
        equal(routes.map(route => route.id), ["w6"]);
        equal(store.state.result, result);
        equal(store.state.cards.find(value => value.expansion === "n64"), card);
        equal(store.state.cards.find(value => value.expansion === "dreamcast"), oldCards[1]);
      });
    }
  });

  await test("task.failed_and_cancelled_keeps_publish_the_recorded_check_before_continue", async () => {
    const oldCards = copy(states.find(view => view.id === "w6-on").cards);
    const card = { ...oldCards[0], state: "off", trees: ["extracted.off"], used: null };
    const result = { kind: "expansionChecked", expansion: "n64", card,
      notices: [{ source: "expansion", rule: "cleanupLeft", code: "io.failed", args: {}, detail: "synthetic cleanup refusal" }],
      checked: { tree: "extracted.off", intact: true, checkedFiles: 1, checkedBytes: 1,
        damage: [], damageCount: 0, extra: [], extraCount: 0, pinsHold: null, recorded: true } };
    for (const outcome of ["failed", "cancelled"]) {
      await controlled(states.find(view => view.id === "w3-expansion-remove"), async () => null,
        async ({ controller, sync, routes }) => {
          store.set({ result: { kind: "expansionSwitched", expansion: "dreamcast" }, cards: oldCards });
          const finished = { kind: "finished", outcome, changes: "rolledBack", result,
            ...(outcome === "failed" ? { error: copy(states.find(view => view.id === "w3-failed").events.at(-1).error) } : {}) };
          await sync({ from: "w6", finished });
          await settled();
          equal(routes, []);
          equal(store.state.job.finished, finished);
          equal(store.state.result, result);
          equal(store.state.cards.find(value => value.expansion === "n64"), card);
          equal(store.state.cards.find(value => value.expansion === "dreamcast"), oldCards[1]);
          controller.continue();
          equal(routes, [{ id: "w6", params: {} }]);
          equal(store.state.result, result);
          equal(store.state.cards.find(value => value.expansion === "n64"), card);
        });
    }
  });

  await test("task.hand_over_waits_for_native_exit_without_routing_or_relaunching", async () => {
    for (const kind of ["updated", "recovered", "alreadyCurrent"]) {
      const result = { ...copy(states.find(view => view.id === "w4-updated").events.at(-1).result), kind, handOver: true };
      await controlled(install, async () => null, async ({ sync, routes, calls, announcements }) => {
        await sync({ finished: { kind: "finished", outcome: "succeeded", changes: "committed", result } });
        equal(routes, []);
        equal(calls, []);
        assert(announcements.some(([key]) => key === "common.handOver"), "Hand-over had no spoken status");
      });
      const view = copy(install);
      view.events.push({ kind: "finished", outcome: "succeeded", changes: "committed", result });
      await window.gdlCheck.show(view);
      assert(root().textContent.includes(words("common.handOver")), "Hand-over had no visible status");
      equal(control("w3-stop"), null);
      equal(control("w3-continue"), null);
    }
  });

  await test("task.an_automatic_update_says_the_game_follows", async () => {
    const view = states.find(value => value.id === "w3-automatic-update");
    equal(view.session.hint, "automaticUpdate");
    const before = ipc.calls().length;
    await window.gdlCheck.show(view);
    equal(router.current().id, "w3");
    const line = document.getElementById("w3-automatic");
    assert(line && !line.closest("[hidden]"), "The automatic update does not say the game follows");
    equal(line.textContent, words("page.w3.automatic"));
    const title = root().querySelector("h1");
    assert(title.compareDocumentPosition(line) & Node.DOCUMENT_POSITION_FOLLOWING,
      "The line does not follow the title");
    equal(root().querySelectorAll("#w3-automatic").length, 1);
    assert(control("w3-stop"), "The automatic update lost its Stop");
    equal(window.gdlCheck.missingStrings(), []);
    // Progress keeps the line where it is.
    store.jobEvent({ kind: "progress", done: 7, total: 10, unit: "bytes" });
    await settled();
    equal(document.getElementById("w3-automatic"), line);
    // An update the player started says nothing of the game.
    await window.gdlCheck.show(states.find(value => value.id === "w3-update-download"));
    equal(document.getElementById("w3-automatic"), null);

    // Ended, the update no longer promises the game: a kept change never starts it.
    const ended = copy(view);
    ended.events.push({ kind: "finished", outcome: "cancelled", changes: "kept", result: null, error: null });
    await window.gdlCheck.show(ended);
    equal(document.getElementById("w3-automatic"), null);
    assert(root().textContent.includes(words("changes.kept")), "The kept change is not reported");
    // Nor does a job the player starts after it in the same window, the hint still the automatic
    // update's: the line belongs to the session's own job alone.
    const recovery = copy(states.find(value => value.id === "w3-recover").events.find(event => event.kind === "started"));
    recovery.jobId = `${view.session.job.jobId}-recovery`;
    store.jobEvent(recovery);
    await settled();
    equal([store.state.job.jobId, store.state.job.finished ?? false], [recovery.jobId, false]);
    equal(router.current().id, "w3");
    equal(document.getElementById("w3-automatic"), null);
    equal(ipc.calls().length, before);
  });

  await test("task.progress_announcements_wait_for_both_the_step_and_the_time_gap", async () => {
    let clock = 0;
    await controlled(install, async () => null, async ({ sync, announcements }) => {
      await sync({ progress: { kind: "progress", done: 0, total: 100, unit: "bytes" } });
      announcements.length = 0;
      const heard = () => announcements.filter(([key]) => key === "page.w3.live.progress");
      for (const [time, done, count] of [[14999, 10, 0], [15000, 9, 0], [15001, 10, 1],
        [30001, 19, 1], [30002, 20, 2]]) {
        clock = time;
        await sync({ progress: { kind: "progress", done, total: 100, unit: "bytes", item: "never-announced.bin" } });
        equal(heard().length, count);
      }
      equal(heard().map(([key, args]) => words(key, args)), [10, 20].map(percent =>
        words("page.w3.live.progress", { percent: dom.A.count(percent) })));
      assert(!JSON.stringify(announcements).includes("never-announced.bin"), "A current file entered the live region");
    }, { now: () => clock });
  });

  await window.gdlCheck.show(welcome);
});

window.gdlPageTestGroups.push(async ({ test, equal, assert, dom, taskTurn }) => {
  const [store, ipc, install, art, router, errors] = await Promise.all([
    import(new URL("js/store.js", location.href)),
    import(new URL("js/ipc.js", location.href)),
    import(new URL("js/pages/w2.js", location.href)),
    import(new URL("js/art.js", location.href)),
    import(new URL("js/router.js", location.href)),
    import(new URL("js/components/error.js", location.href)),
  ]);
  const states = await ipc.call("selfcheck_states");
  const welcome = states.find(view => view.id === "w1");
  const empty = states.find(view => view.id === "w2-empty");
  const ready = states.find(view => view.id === "w2-ready");
  const copy = value => JSON.parse(JSON.stringify(value));
  const root = () => document.getElementById("gdl-root");
  const words = (key, args = {}) => dom.say(dom.el("span"), key, args).textContent;
  const settled = taskTurn;
  /** Redraws Install through something it reads, as any change of its session does. */
  const redraw = () => store.set({ session: { ...store.state.session,
    expansionsShown: !store.state.session.expansionsShown } });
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
    const { beforeMount, mountParams, ...controllerOptions } = options;
    const controller = install.createController({ bridge, checking: true,
      navigate: (id, params) => routes.push({ id, params }),
      announce: (...args) => announcements.push(args), alert: (...args) => alerts.push(args), ...controllerOptions });
    beforeMount?.();
    controller.mount(mountParams);
    try { await task({ controller, bridge, calls, routes, announcements, alerts }); }
    finally { controller.dispose(); await window.gdlCheck.show(welcome); }
  }

  /** Uses ordinary router redraws with a synthetic bridge owned by this page visit. */
  async function rendered(answer, task, options = {}) {
    const calls = [];
    const bridge = {
      call: async (name, args = {}) => { calls.push({ name, args }); return answer(name, args); },
      channel: onmessage => ({ onmessage }),
    };
    const unregister = router.register("w2-test", { ...install,
      render: context => ({ ...install.render({ ...context, bridge, checking: true, ...options }), id: "w2-test" }) });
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

  await test("install.returned_chooser_intents_are_consumed_once_and_replan_after_cancel", async () => {
    for (const action of ["chooseSource", "chooseFolder"]) {
      for (const chosen of [false, true]) {
        const destination = "/synthetic/returned-destination";
        const sourcePath = "/synthetic/returned-source.iso";
        const intent = { action, error: { ...refusal("synthetic job refusal"), actions: [action] } };
        await controlled({ folder: destination, status: status(destination), source: source(sourcePath), plan: null },
          async (name, args) => {
            if (name === "pick_source") return chosen ? source(sourcePath) : null;
            if (name === "pick_folder") return chosen ? status(destination) : null;
            if (name === "plan_install") return plan(args.folder, "fresh-after-choice");
            throw new Error("A returned chooser started an unrelated command");
          }, async ({ controller, bridge, calls }) => {
            controller.mount(intent);
            await settled();
            controller.mount(intent);
            await settled();
            const picker = action === "chooseSource" ? "pick_source" : "pick_folder";
            equal(calls.map(call => call.name), [picker, "plan_install"]);
            equal(calls[0].args, action === "chooseSource" ? { slot: "gamecube" } : {});
            equal(calls[1].args, { source: sourcePath, folder: destination });
            equal(store.state.install.plan.planId, "fresh-after-choice");
            controller.dispose();
            const returned = install.createController({ bridge, checking: false });
            try {
              returned.mount(intent);
              await settled();
              equal(calls.map(call => call.name), [picker, "plan_install"]);
            } finally { returned.dispose(); }
          }, { checking: false, mountParams: intent });
      }
    }
  });

  await test("install.a_returned_retry_starts_only_the_freshly_checked_plan", async () => {
    const destination = "/synthetic/retry-destination";
    const sourcePath = "/synthetic/retry-source.iso";
    const intent = { action: "retry", error: refusal("synthetic job failure") };
    await controlled({ folder: destination, status: status(destination), source: source(sourcePath),
      plan: plan(destination, "consumed-plan") }, async (name, args) => {
      if (name === "install_inspect") return status(args.path);
      if (name === "plan_install") return plan(args.folder, "fresh-retry-plan");
      if (name === "job_start") return { jobId: "retried-job" };
      throw new Error("Retry started an unrelated command");
    }, async ({ controller, bridge, calls, routes }) => {
      controller.mount(intent);
      await new Promise(resolve => setTimeout(resolve, 450));
      await settled();
      equal(calls.map(call => call.name), ["install_inspect", "plan_install", "job_start"]);
      equal(calls[0].args, { path: destination });
      equal(calls[1].args, { source: sourcePath, folder: destination });
      equal(calls[2].args.planId, "fresh-retry-plan");
      equal(routes.map(route => route.id), ["w3"]);
      equal(store.state.job.jobId, "retried-job");
      controller.mount(intent);
      await settled();
      equal(calls.length, 3);
      controller.dispose();
      const returned = install.createController({ bridge, checking: false });
      try {
        returned.mount(intent);
        await new Promise(resolve => setTimeout(resolve, 450));
        await settled();
        equal(calls.map(call => call.name), ["install_inspect", "plan_install", "job_start"]);
      } finally { returned.dispose(); }
    }, { checking: false, mountParams: intent });
  });

  await test("install.a_returned_retry_cannot_start_after_a_new_refusal", async () => {
    const destination = "/synthetic/refused-retry";
    const blocker = copy(states.find(view => view.id === "w2-blocker-notWritable").install.blockers[0]);
    for (const refusedAt of ["inspect", "plan"]) {
      await controlled({ folder: destination, status: status(destination), source: source("/synthetic/retry.iso"),
        plan: plan(destination, "consumed-plan") }, async (name, args) => {
        if (name === "install_inspect") return { ...status(args.path),
          ...(refusedAt === "inspect" ? { ready: false, blockers: [blocker] } : {}) };
        if (name === "plan_install") return { ...plan(args.folder, "refused-plan"), ready: false, blockers: [blocker] };
        throw new Error("A refused retry started another command");
      }, async ({ calls, routes }) => {
        await new Promise(resolve => setTimeout(resolve, 450));
        await settled();
        equal(calls.map(call => call.name), refusedAt === "inspect" ? ["install_inspect"]
          : ["install_inspect", "plan_install"]);
        equal(routes, []);
        equal(store.state.job, null);
      }, { checking: false, mountParams: { action: "retry", error: refusal("synthetic job failure") } });
    }
  });

  await test("install.a_changed_choice_cannot_inherit_a_pending_job_retry", async () => {
    const destination = "/synthetic/original-destination";
    const changed = "/synthetic/changed-destination";
    await controlled({ folder: destination, status: status(destination), source: source("/synthetic/retry.iso"),
      plan: null }, async (name, args) => {
      if (name === "pick_folder") return status(changed);
      if (name === "plan_install") return plan(args.folder, "new-choice-plan");
      throw new Error("A changed choice inherited the earlier retry");
    }, async ({ controller, calls, routes }) => {
      await controller.chooseFolder();
      await settled();
      equal(calls.map(call => call.name), ["pick_folder", "plan_install"]);
      equal(store.state.install.folder, changed);
      equal(store.state.install.plan.planId, "new-choice-plan");
      equal(routes, []);
      equal(store.state.job, null);
    }, { checking: false, mountParams: { action: "retry", error: refusal("synthetic job failure") } });
  });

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
        const reasons = ["checking", "disc", "discRefused", "folder", "folderOther", "space"]
          .map(reason => words(`page.w2.waits.${reason}`)).concat(words("page.w2.refusal"));
        assert(reasons.some(reason => description.includes(reason)), "Waiting Install has no reason");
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

  await test("install.the_disc_title_is_literal_and_a_titleless_disc_has_a_fallback", async () => {
    const view = copy(ready);
    view.source.title = "<disc> synthetic title";
    await window.gdlCheck.show(view);
    assert(root().textContent.includes(view.source.title), "The line lost the supplied disc title");
    equal(root().querySelector("disc"), null);
    Object.assign(view.source, { title: null, console: null, region: null, serial: null, revision: null, sizeBytes: null });
    await window.gdlCheck.show(view);
    assert(root().textContent.includes(words("page.w2.disc.untitled")), "A titleless disc has no honest fallback");
    for (const absent of ["undefined", "null"]) {
      assert(!root().textContent.includes(absent), `Unknown metadata exposed ${absent}`);
    }
  });

  await test("install.a_refusal_says_its_remedy_and_offers_its_detail_to_copy", async () => {
    const view = copy(states.find(value => value.id === "w2-blocker-notWritable"));
    const blocker = view.install.blockers[0];
    // A finding carries no technical detail on the wire, so nothing is offered to copy.
    equal(blocker.detail, undefined);
    await window.gdlCheck.show(view);
    let refusal = document.getElementById("w2-refused");
    const args = errors.typedArguments(blocker, view.session.launcher.platform);
    for (const part of ["title", "body"]) {
      const said = words([`error.${blocker.code}.${blocker.rule}.${part}`, `error.${blocker.code}.${part}`], args);
      assert(said && refusal.textContent.includes(said), `The refusal lost its ${part}`);
    }
    equal([...refusal.querySelectorAll("button")].map(node => node.dataset.focus), ["w2-chooseFolder"]);
    // A refusal that carries its technical reason offers it to copy, after its remedy.
    blocker.detail = "synthetic detail";
    await window.gdlCheck.show(view);
    refusal = document.getElementById("w2-refused");
    equal([...refusal.querySelectorAll("button")].map(node => node.dataset.focus), ["w2-chooseFolder", "w2-copyDetails"]);
    equal(refusal.querySelectorAll(".is-sel").length, 1);
    assert(refusal.querySelector('[data-focus="w2-chooseFolder"]').classList.contains("is-sel"), "The remedy is not the refusal's choice");
    equal(document.getElementById("w2-space").textContent, words("page.w2.waits.folder"));
    // A refusal whose own first choice copies the detail offers it once.
    Object.assign(blocker, { code: "internal", rule: "refused", args: {}, detail: "synthetic" });
    await window.gdlCheck.show(view);
    equal([...document.getElementById("w2-refused").querySelectorAll("button")].map(node => node.dataset.focus), ["w2-copyDetails"]);
    // No folder answers it, so Install does not wait for one.
    equal(document.getElementById("w2-space").textContent, words("page.w2.refusal"));
  });

  await test("install.a_notice_says_its_body_under_its_title", async () => {
    const view = copy(states.find(value => value.id === "w2-several-notices"));
    await window.gdlCheck.show(view);
    const notices = [...root().querySelectorAll(".gdl-destination .gdl-notice")];
    equal(notices.length, view.install.warnings.length);
    for (const notice of notices) {
      equal(notice.querySelectorAll("p").length, 2);
      assert(notice.querySelector(".gdl-notice-facts").textContent.trim(), "A notice lost its body");
      equal(notice.querySelectorAll("button").length, 0);
    }
    equal(window.gdlCheck.missingStrings(), []);
  });

  await test("install.dragging_changes_the_source_step_without_hiding_the_folder", async () => {
    await window.gdlCheck.show(states.find(value => value.id === "w2-drag-over"));
    assert(root().textContent.includes(words("page.w2.disc.dragOver")), "The dropped file has no release instruction");
    assert([...root().querySelectorAll(".gdl-path")].some(node => node.textContent === empty.install.path),
      "Dragging hid the destination");
    assert(button("page.w2.folder.change"), "Dragging removed the destination chooser");
    equal(root().querySelector('[data-focus="choose-source"]'), null);
  });

  await test("install.file_refusals_say_what_to_use_without_a_which_link", async () => {
    for (const suffix of ["unsupportedContainer", "archive", "unrecognized", "otherGame", "otherRevision"]) {
      const view = copy(states.find(value => value.id === `w2-source-${suffix}`));
      view.confirm = "which";
      await window.gdlCheck.show(view);
      await settled();
      const refusal = document.getElementById("w2-source-refused");
      assert(refusal, `${suffix} lost its refusal`);
      // With no help link and no lead-in, the refusal's own words must say what to use instead.
      const problem = view.source.problem;
      const args = errors.typedArguments(problem, view.session.launcher.platform);
      for (const part of ["title", "body"]) {
        const said = words([`error.${problem.code}.${problem.rule}.${part}`, `error.${problem.code}.${part}`], args);
        assert(said && refusal.textContent.includes(said), `${suffix} lost its ${part}`);
      }
      assert(button("page.w2.disc.chooseAnother"), `${suffix} has no replacement chooser`);
      equal(root().querySelector('[data-focus="which-files"], .gdl-source-choices .gdl-link'), null);
      equal(document.querySelector("dialog[open]"), null);
    }
  });

  await test("install.destination_actions_keep_the_native_destination_rules", () => {
    const cases = [
      ["system.unsupported", "unsupported", []],
      ["folder.otherInstaller", "reservedName", ["useDefaultFolder", "chooseFolder"]],
      ["folder.otherInstaller", "otherInstaller", ["useDefaultFolder", "chooseFolder"]],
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

  await test("install.a_redraw_does_not_cancel_a_pending_source_read", async () => {
    const pending = deferred();
    await controlled({}, (name, args) => name === "source_identify" ? pending.promise : plan(args.folder),
      async ({ controller }) => {
        const read = controller.source("/synthetic/current.iso");
        await settled();
        redraw();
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
      redraw();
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

  await test("install.forwarded_and_dropped_paths_are_each_read_once", async () => {
    await controlled({}, (name, args) => {
      if (name === "install_inspect") return status(args.path);
      if (name === "source_identify") return source(args.path);
      if (name === "plan_install") return plan(args.folder);
      throw new Error(`Unexpected command ${name}`);
    }, async ({ calls }) => {
      store.event("open-paths", { paths: ["/synthetic/first.iso", "/synthetic/second.iso"], from: "secondStart" });
      await settled();
      await settled();
      store.event("tauri://drag-enter", { paths: ["/synthetic/drop.iso"], position: { x: 1, y: 2 } });
      store.event("tauri://drag-drop", { paths: ["/synthetic/drop.iso", "/synthetic/second-drop.iso"], position: { x: 1, y: 2 } });
      await settled();
      await settled();
      redraw();
      await settled();
      // Every file finds its own line, so each is read, in the order it was given.
      equal(calls.filter(call => call.name === "source_identify"), [
        { name: "source_identify", args: { path: "/synthetic/first.iso", slot: "gamecube" } },
        { name: "source_identify", args: { path: "/synthetic/second.iso", slot: "gamecube" } },
        { name: "source_identify", args: { path: "/synthetic/drop.iso", slot: "gamecube" } },
        { name: "source_identify", args: { path: "/synthetic/second-drop.iso", slot: "gamecube" } },
      ]);
      equal(store.state.install.dragging, false);
    }, { checking: false });
  });

  await test("install.entry_reads_each_native_forwarded_path", async () => {
    await controlled({}, (name, args) => {
      if (name === "source_identify") return source(args.path);
      if (name === "plan_install") return plan(args.folder);
      throw new Error(`Unexpected command ${name}`);
    }, async ({ calls }) => {
      await settled();
      await settled();
      equal(calls.filter(call => call.name === "source_identify"),
        [{ name: "source_identify", args: { path: "/synthetic/entry.iso", slot: "gamecube" } },
          { name: "source_identify", args: { path: "/synthetic/second.iso", slot: "gamecube" } }]);
      equal(store.state.session.paths, []);
    }, { checking: false, beforeMount: () => store.set({ session: { ...store.state.session,
      paths: ["/synthetic/entry.iso", "/synthetic/second.iso"] } }) });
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

  await test("install.a_wrong_slot_dump_moves_to_its_own_line_only_where_expansions_show", async () => {
    const wrong = copy(states.find(value => value.id === "w2-wrong-slot").source);
    const dumps = states.find(value => value.id === "w2-dumps-chosen").dumps;
    for (const slot of ["n64", "dreamcast"]) {
      for (const expansionsShown of [false, true]) {
        const routes = [];
        await rendered((name, args) => {
          if (name === "source_identify") return { ...copy(dumps.find(dump => dump.slot === args.slot)), path: args.path };
          throw new Error(`The move started ${name}`);
        }, async calls => {
          const source = { ...wrong, problem: { ...wrong.problem, args: { ...wrong.problem.args, found: slot } } };
          store.set({ install: { ...store.state.install, source }, session: { ...store.state.session, expansionsShown } });
          await settled();
          const action = root().querySelector('[data-focus="use-other-slot"]');
          equal(Boolean(action), expansionsShown);
          action?.click();
          await settled();
          await settled();
          equal(routes, []);
          equal(calls, expansionsShown ? [{ name: "source_identify", args: { path: wrong.path, slot } }] : []);
          if (expansionsShown) {
            equal(store.state.install.source, null);
            equal(store.state.install.dumps[slot].path, wrong.path);
            assert(root().querySelector(`[data-focus="clear-${slot}"]`), "The moved dump has no line of its own");
          }
        }, { navigate: (id, params) => routes.push({ id, params }) });
      }
    }
  });

  await test("install.a_replaced_navigation_callback_owns_the_next_rendered_action", async () => {
    const first = [];
    const second = [];
    const options = { navigate: (id, params) => first.push({ id, params }) };
    const expected = [{ id: "w3", params: undefined }];
    let jobs = 0;
    await rendered(name => {
      assert(name === "job_start", "Starting an accepted plan made another command");
      jobs += 1;
      return { jobId: `synthetic-job-${jobs}` };
    }, async calls => {
      store.set({ install: { ...store.state.install, source: copy(ready.source), plan: plan(empty.install.path) } });
      await settled();
      button("page.w2.install").click();
      await settled();
      equal(first, expected);
      options.navigate = (id, params) => second.push({ id, params });
      redraw();
      await settled();
      redraw();
      await settled();
      button("page.w2.install").click();
      await settled();
      equal(first, expected);
      equal(second, expected);
      equal(calls.map(call => call.name), ["job_start", "job_start"]);
    }, options);
  });

  await test("install.each_expansion_has_its_own_optional_line_only_where_expansions_show", async () => {
    for (const id of ["w2-ready", "w2-expansions-hidden"]) {
      const view = states.find(value => value.id === id);
      await window.gdlCheck.show(view);
      const names = [...root().querySelectorAll(".gdl-step-heading .gdl-marble")].map(node => node.textContent);
      equal(names, view.session.expansionsShown
        ? [words("page.w2.step1"), words("page.w2.step.n64"), words("page.w2.step.dreamcast"), words("page.w2.step2")]
        : [words("page.w2.step1"), words("page.w2.step2")]);
      for (const slot of ["n64", "dreamcast"]) {
        equal(Boolean(root().querySelector(`[data-focus="choose-${slot}"]`)), view.session.expansionsShown);
        equal(root().querySelector(`[data-focus="clear-${slot}"]`), null);
      }
      // An expansion nobody chose never keeps Install waiting.
      equal(button("page.w2.install").getAttribute("aria-disabled"), null);
      if (view.session.expansionsShown) equal([...root().querySelectorAll(".gdl-dump > p")].map(node => node.textContent),
        [words("page.w2.dump.empty"), words("page.w2.dump.empty")]);
    }
  });

  await test("install.a_dump_is_read_into_its_line_cleared_from_it_and_a_refusal_stops_nothing", async () => {
    const dumps = states.find(value => value.id === "w2-dumps-chosen").dumps;
    const refused = copy(states.find(value => value.id === "w2-dump-refused").dumps[0]);
    await rendered((name, args) => {
      if (name === "pick_source") return args.slot === "n64" ? refused : copy(dumps.find(dump => dump.slot === args.slot));
      throw new Error(`A dump's line started ${name}`);
    }, async calls => {
      store.set({ install: { ...store.state.install, source: copy(ready.source), plan: plan(empty.install.path) } });
      await settled();
      for (const slot of ["n64", "dreamcast"]) {
        root().querySelector(`[data-focus="choose-${slot}"]`).click();
        await settled();
        await settled();
      }
      equal(calls, [{ name: "pick_source", args: { slot: "n64" } }, { name: "pick_source", args: { slot: "dreamcast" } }]);
      const said = document.getElementById("w2-n64-refused").textContent;
      assert(said.includes(words([`error.${refused.problem.code}.${refused.problem.rule}.title`])), "A refused dump lost its reason");
      assert(said.includes(words("page.w2.dump.skipped")), "A refused dump does not say it is skipped");
      equal(store.state.install.dumps.dreamcast.verdict, "supported");
      // The game installs whatever a dump's line says.
      equal(button("page.w2.install").getAttribute("aria-disabled"), null);
      root().querySelector('[data-focus="clear-n64"]').click();
      await settled();
      equal(store.state.install.dumps.n64, null);
      equal(document.getElementById("w2-n64-refused"), null);
      equal(root().querySelector('[data-focus="clear-n64"]'), null);
      assert(root().querySelector('[data-focus="clear-dreamcast"]'), "Clearing one dump cleared the other");
    });
  });

  await test("install.a_dropped_dump_finds_its_own_line_and_leaves_the_disc_image", async () => {
    const wrong = copy(states.find(value => value.id === "w2-wrong-slot").source);
    const dumps = states.find(value => value.id === "w2-dumps-chosen").dumps;
    const disc = copy(ready.source);
    await controlled({ source: disc, plan: plan(empty.install.path) }, (name, args) => {
      if (name === "plan_install") return plan(args.folder);
      assert(name === "source_identify", `A dropped dump started ${name}`);
      if (args.slot === "gamecube") return { ...wrong, path: args.path };
      return { ...copy(dumps.find(dump => dump.slot === args.slot)), path: args.path };
    }, async ({ calls }) => {
      store.event("tauri://drag-drop", { paths: ["/synthetic/legends.z64"], position: { x: 1, y: 2 } });
      await settled();
      await settled();
      await settled();
      equal(calls.filter(call => call.name === "source_identify"), [
        { name: "source_identify", args: { path: "/synthetic/legends.z64", slot: "gamecube" } },
        { name: "source_identify", args: { path: "/synthetic/legends.z64", slot: "n64" } },
      ]);
      equal(store.state.install.source, disc);
      equal(store.state.install.dumps.n64.path, "/synthetic/legends.z64");
    }, { checking: false });
  });

  await test("install.the_start_leaves_its_recognised_dumps_and_automatic_choice_to_follow_the_game", async () => {
    const dumps = copy(states.find(value => value.id === "w2-dumps-chosen").dumps);
    const refused = copy(states.find(value => value.id === "w2-dump-refused").dumps[0]);
    const destination = "/synthetic/chosen";
    for (const automatic of [true, false]) {
      await controlled({ folder: destination, status: status(destination), source: copy(ready.source),
        plan: plan(destination), dumps: { n64: refused, dreamcast: dumps[1] }, automatic }, name => {
        assert(name === "job_start", "Starting made another command");
        return { jobId: "synthetic-follow" };
      }, async ({ controller, routes }) => {
        await controller.start();
        equal(routes, [{ id: "w3", params: undefined }]);
        equal(store.state.install.follow, { jobId: "synthetic-follow", folder: destination,
          automatic: automatic ? null : false, queue: [{ slot: "dreamcast", path: dumps[1].path }],
          failures: {}, result: null, reading: null });
      });
    }
  });

  await test("install.a_current_ready_plan_starts_once_and_keeps_early_events", async () => {
    const pending = deferred();
    const events = copy(states.find(value => value.id === "w3-install").events);
    const destination = "/synthetic/chosen <installation>";
    await controlled({ folder: destination, status: status(destination), source: copy(ready.source),
      plan: plan(destination, ready.installPlan.planId) }, (name, args) => {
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
      equal(store.state.job.folder, destination);
      equal(store.state.job.progress, events.at(-1));
      equal(routes.map(route => route.id), ["w3"]);
      assert(store.state.session.start.path !== destination, "The destination fixture reused the startup folder");
      router.go("w3");
      await settled();
      equal([...root().querySelectorAll(".gdl-path")].map(node => node.textContent), [destination]);
      equal(root().querySelector("installation"), null);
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
      ["page.w2.title", "w2 Install title", 42],
      ["page.w2.install", "Install", 38],
      ["page.w2.step1", "step Your disc image", 29],
      ["page.w2.step2", "step Where to install", 29],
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
  const [words, items, notices, errors, technical, dialogs, marks, bars, stacks] = await Promise.all([
    import(new URL("js/components/word.js", location.href)),
    import(new URL("js/components/item.js", location.href)),
    import(new URL("js/components/notice.js", location.href)),
    import(new URL("js/components/error.js", location.href)),
    import(new URL("js/components/tech.js", location.href)),
    import(new URL("js/components/dialog.js", location.href)),
    import(new URL("js/components/marks.js", location.href)),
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
  await test("marble.native_joined_names_remain_whole_in_refusal_wording", async () => {
    const ipc = await import(new URL("js/ipc.js", location.href));
    const states = await ipc.call("selfcheck_states");
    // The first case is Finding.collision from the native IPC golden.
    const findings = [
      [{ code: "folder.collision", rule: "collision", args: { names: "Gauntlet, gauntlet.exe" } }, "names"],
      [states.find(view => view.id === "w2-blocker-collision").install.blockers[0], "names"],
      [states.find(view => view.id === "w2-blocker-otherInstaller").install.blockers[0], "markers"],
    ];
    for (const [finding, name] of findings) {
      const argument = finding.args[name];
      equal(errors.typedArguments(finding)[name], dom.A.text(argument));
      const body = dom.say(dom.el("p"), [`error.${finding.code}.${finding.rule}.body`, `error.${finding.code}.body`],
        errors.typedArguments(finding));
      if (name === "names") assert(body.textContent.includes(argument), "The joined native names were split or changed");
    }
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
    equal(shadowed.textContent, "It uses the copy in the installation's assets folder.");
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
  await test("marble.one_line_technical_regions_keep_a_full_keyboard_target", () => {
    const frame = technical.tech("internal (refused)", "common.technicalDetails", { focus: "synthetic-one-line-tech" });
    document.querySelector("#gdl-root .gdl-scroller").append(frame);
    const region = frame.firstElementChild;
    try {
      assert(parseFloat(getComputedStyle(region).minHeight) >= 44, "A one-line technical region has no full target height");
      equal(getComputedStyle(frame).overflow, "visible");
      const audit = window.gdlCheck.audit();
      if (audit.layout) {
        assert(region.getBoundingClientRect().height >= 44, "A one-line technical region is too short");
        assert(!audit.missedTargets.includes("synthetic-one-line-tech"), "The technical region failed its target probes");
      }
    } finally { frame.remove(); }
  });
  await test("marble.marks_facts_and_navigation_keep_their_semantics", () => {
    for (const kind of ["tick", "ring", "wedge", "cross"]) {
      const mark = marks.mark(kind);
      equal(mark.namespaceURI, "http://www.w3.org/2000/svg");
      equal(mark.getAttribute("aria-hidden"), "true");
      equal(mark.getAttribute("viewBox"), "0 0 20 20");
      assert(mark.querySelector("path"), "A state mark has no drawing");
    }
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

window.gdlPageTestGroups.push(async ({ test, equal, assert, strings, dom, taskTurn, selectionText, waitForText }) => {
  const [store, router, ipc, welcome, install, about] = await Promise.all([
    import(new URL("js/store.js", location.href)),
    import(new URL("js/router.js", location.href)),
    import(new URL("js/ipc.js", location.href)),
    import(new URL("js/pages/w1.js", location.href)),
    import(new URL("js/pages/w2.js", location.href)),
    import(new URL("js/pages/w17.js", location.href)),
  ]);
  const states = await ipc.call("selfcheck_states");
  const base = states.find(view => view.id === "w1");
  const aboutView = states.find(view => view.id === "w17");
  const copy = value => JSON.parse(JSON.stringify(value));
  const root = () => document.getElementById("gdl-root");
  const action = (id, host = root()) => host.querySelector(`[data-focus="${id}"]`);
  const words = (key, args = {}) => dom.say(dom.el("span"), key, args).textContent;
  const settled = taskTurn;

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

  await test("welcome.offers_install_without_details_or_a_which_link", async () => {
    await window.gdlCheck.show(base);
    equal([...root().querySelectorAll(".gdl-bar [data-focus]")].map(node => node.dataset.focus), ["about"]);
    equal(root().querySelectorAll(".is-sel").length, 1);
    equal(action("install").classList.contains("is-sel"), true);
    equal(action("details"), null);
    equal(document.getElementById("w1-said"), null);
    equal(action("which-files"), null);
    equal(document.querySelector("dialog[open]"), null);
  });

  await test("welcome.install_is_not_lit_on_arrival", async () => {
    await window.gdlCheck.show(base);
    const install = action("install");
    // Install stays the page's primary action, but only the pointer lights it.
    equal(install.classList.contains("is-sel"), true);
    const glows = [...install.querySelectorAll(".gdl-glow")];
    assert(glows.length > 0, "Install has no glow to keep unlit");
    equal(glows.map(glow => Number(getComputedStyle(glow).opacity)), glows.map(() => 0));
    const label = install.querySelector(".gdl-label");
    assert(getComputedStyle(label).getPropertyValue("-webkit-text-fill-color") !== "rgb(255, 255, 255)",
      "Install's label is lit white");
    assert(document.activeElement === root().querySelector("h1"), "Arrival did not focus the heading");
  });

  await test("welcome.names_no_alpha", async () => {
    const alpha = text => /alpha/i.test(text);
    for (const view of states.filter(view => view.page === "W1")) {
      await window.gdlCheck.show(copy(view));
      assert(!alpha(root().querySelector("main").textContent), `${view.id}: the welcome names the alpha`);
      equal([...strings.usedKeys(), ...window.gdlCheck.missingStrings()].filter(alpha), []);
    }
    await window.gdlCheck.show(base);
  });

  await test("welcome.no_lede_is_drawn", async () => {
    const lede = key => key.startsWith("page.w1.lede.");
    equal(["page.w1.lede.1", "page.w1.lede.2", "page.w1.lede.3"].filter(key => strings.has(key)), []);
    for (const view of states.filter(view => view.page === "W1")) {
      await window.gdlCheck.show(view);
      equal(root().querySelector(".gdl-w1-lede"), null);
      equal([...strings.usedKeys(), ...window.gdlCheck.missingStrings()].filter(lede), []);
    }
    await window.gdlCheck.show(base);
    // Nothing stands between the title and the one choice.
    equal([...root().querySelector(".gdl-w1").children].map(node => node.className.split(" ")[0]),
      ["gdl-w1-title", "gdl-stack", "gdl-w1-problems"]);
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

  await test("welcome.offers_install_alone", async () => {
    const removed = key => key === "page.w1.installed" || key.startsWith("page.w1.locate.")
      || key.startsWith("common.locate.");
    equal(["page.w1.installed", "page.w1.locate.none", "page.w1.locate.installThere"].filter(key => strings.has(key)), []);
    equal(states.filter(view => view.id === "w1-locate-none"), []);
    for (const view of states.filter(view => view.page === "W1")) {
      await window.gdlCheck.show(view);
      equal([...root().querySelectorAll("main button")].filter(button => !button.closest(".gdl-bar"))
        .map(button => button.dataset.focus), ["install"]);
      equal(root().querySelectorAll("main .gdl-pair, main .gdl-path").length, 0);
      equal([...strings.usedKeys(), ...window.gdlCheck.missingStrings()].filter(removed), []);
    }
    await window.gdlCheck.show(base);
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

  await test("welcome.choose_folder_opens_install_to_choose", async () => {
    const view = copy(base);
    view.session.start.suggested = null;
    const failure = { code: "folder.notDirectory", rule: "notDirectory", args: { path: "/synthetic/default" },
      actions: ["chooseFolder", "useDefaultFolder"], detail: "Synthetic default folder refusal" };
    const calls = [];
    const before = ipc.calls().length;
    await mounted(welcome, view, { bridge: { call: async name => { calls.push(name); throw failure; } } }, async host => {
      action("install", host).click();
      await settled();
      assert(host.querySelector('[role="alert"]'), "A refused default folder remained silent");
      equal(host.querySelectorAll(".is-sel").length, 1);
      action("w1-error-chooseFolder", host).click();
      await settled();
      equal(calls, ["install_default"]);
      equal(router.current().id, "w2");
      router.go("w17");
      const asked = store.state.history.at(-1);
      equal(asked, { id: "w2", params: { action: "chooseFolder" } });
      equal(ipc.calls().slice(before).map(call => call.name)
        .filter(name => ["install_default", "install_locate"].includes(name)), []);
      // Install runs the request as its own Change..., never the default that was refused.
      const picks = [];
      const controller = install.createController({ checking: false,
        bridge: { call: async name => { picks.push(name); return null; } } });
      try { controller.mount(asked.params); await settled(); } finally { controller.dispose(); }
      equal(picks, ["pick_folder"]);
    });
  });

  await test("welcome.install_and_add_expansion_offer_no_details_page", async () => {
    // A refusal's or a notice's own disclosure stays; the page itself has none to open.
    const own = node => node.closest(".gdl-error, .gdl-notice");
    for (const view of states.filter(view => ["W1", "W2", "W7"].includes(view.page))) {
      await window.gdlCheck.show(view);
      await settled();
      equal(action("details"), null);
      equal([...root().querySelectorAll("main .gdl-details, main [aria-expanded]")].filter(node => !own(node))
        .map(node => node.dataset.focus), []);
      equal(root().querySelector(".gdl-w2-details, .gdl-w1-details, #w7-details"), null);
      for (const key of ["page.w1.details.needs", "page.w2.details.read", "common.legendsRecommended"]) {
        equal(strings.has(key), false);
      }
    }
    await window.gdlCheck.show(base);
  });

  await test("welcome.which_files_is_offered_on_no_page", async () => {
    const which = key => key === "common.whichFiles" || key.startsWith("dialog.which.");
    equal(["common.whichFiles", "dialog.which.title", "dialog.which.gamecube", "dialog.which.n64",
      "dialog.which.dreamcast", "dialog.which.never", "dialog.which.read"].filter(key => strings.has(key)), []);
    equal(states.filter(view => view.id === "w1-which-files"), []);
    for (const view of states.filter(view => ["W1", "W2", "W7"].includes(view.page))) {
      const shown = copy(view);
      // The request that opened the guidance before now opens nothing.
      shown.confirm = "which";
      await window.gdlCheck.show(shown);
      await settled();
      equal([router.current().id, action("which-files")], [view.page.toLowerCase(), null]);
      equal(document.querySelector("dialog[open], #which-files-dialog, #w7-which"), null);
      equal([...strings.usedKeys(), ...window.gdlCheck.missingStrings()].filter(which), []);
    }
    await window.gdlCheck.show(base);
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

  await test("about.one_link_opens_the_project_page", async () => {
    const calls = [];
    await mounted(about, aboutView, { bridge: { call: async (name, args) => { calls.push({ name, args }); } } }, async host => {
      // Every other action of the page is a disclosure of a notice.
      equal([...host.querySelectorAll(".gdl-item:not(.gdl-details)")].map(link => link.dataset.focus), ["open-project"]);
      equal(action("open-project", host).classList.contains("is-sel"), true);
      equal(action("open-source", host), null);
      equal([strings.has("page.w17.openSource"), strings.has("page.w17.source")], [false, false]);
      action("open-project", host).click();
      await settled();
      equal(calls, [{ name: "open_link", args: { id: "project" } }]);
    });
  });

  await test("about.licences_come_before_lettering", async () => {
    await window.gdlCheck.show(copy(aboutView));
    const page = root().querySelector(".gdl-w17");
    const heading = key => [...page.querySelectorAll(":scope > h2")]
      .find(h2 => h2.querySelector(".gdl-marble").textContent === words(key));
    const part = child => {
      if (child.matches("h1")) return "title";
      if (child === heading("page.w17.licences")) return "licences";
      if (child === heading("page.w17.lettering")) return "lettering";
      for (const [name, selector] of [["facts", ".gdl-w17-facts"], ["link", ".gdl-stack"],
        ["problems", ".gdl-w17-problems"], ["runtime", ".gdl-w17-licences"], ["font", ".gdl-w17-notice"]]) {
        if (child.matches(selector)) return name;
      }
      return child.textContent === words("page.w17.free") ? "free" : `${child.localName}.${child.className}`;
    };
    equal([...page.children].map(part), ["title", "facts", "free", "link", "problems", "licences", "runtime",
      "lettering", "font", "font", "font"]);
    const follows = (first, second) => Boolean(first.compareDocumentPosition(second) & Node.DOCUMENT_POSITION_FOLLOWING);
    assert(follows(action("read-licence-0"), action("read-font-0")), "A font notice is read before the runtime's licences");
  });

  await test("about.the_licence_line_keeps_the_credit_term", async () => {
    await window.gdlCheck.show(copy(aboutView));
    const free = [...root().querySelectorAll(".gdl-w17 > p")].filter(line => line.textContent === words("page.w17.free"));
    equal(free.length, 1);
    // The licence's added term binds the credit; About is one of the launcher's legal notices.
    for (const term of ["GNU General Public License, version 3", "sabishii-bit et al."]) {
      assert(free[0].textContent.includes(term), `The licence line lost "${term}"`);
    }
    assert(free[0].classList.contains("gdl-floor"), "The licence line lost its floor");
  });

  await test("about.a_retried_link_clears_the_refusal_and_restores_its_selected_action", async () => {
    const calls = [];
    const failure = { code: "internal", rule: "refused", args: {}, actions: ["retry"], detail: "synthetic link refusal" };
    await mounted(about, aboutView, { bridge: { call: async (name, args) => {
      calls.push({ name, args });
      if (calls.length === 1) throw failure;
      return null;
    } } }, async host => {
      action("open-project", host).click();
      await settled();
      assert(host.querySelector('[role="alert"]'), "The link refusal was not shown");
      equal(host.querySelectorAll(".is-sel").length, 1);
      action("w17-error-retry", host).click();
      await settled();
      equal(calls, [{ name: "open_link", args: { id: "project" } }, { name: "open_link", args: { id: "project" } }]);
      equal(host.querySelector('[role="alert"]'), null);
      equal(host.querySelectorAll(".is-sel").length, 1);
      equal(action("open-project", host).classList.contains("is-sel"), true);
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
      equal(action("open-project", host).classList.contains("is-sel"), true);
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
        // A response body is read in tasks of the engine's own, so wait for the text itself.
        await waitForText(frame, "  <notice>\nexact text\n");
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
      equal(selectionText(region), text);
      assert(container.textContent.includes(words("common.copyManually")), "Clipboard refusal had no instruction");
    } finally { window.getSelection().removeAllRanges(); container.remove(); }
  });

  await test("details.selected_manual_copy_survives_an_install_page_redraw", async () => {
    await window.gdlCheck.show(states.find(view => view.id === "w2-empty"));
    const text = "  synthetic <diagnostic>\nexact text\n";
    const copyDetails = value => store.act("copyDetails", {
      container: root().querySelector(".gdl-w2"), isCurrent: () => router.current().id === "w2",
      bridge: { call: async () => ({ text: value }) },
      clipboard: { writeText: async () => { throw new Error("synthetic clipboard refusal"); } },
    });
    try {
      await copyDetails(text);
      const wrapper = root().querySelector("[data-copy-details]");
      const region = wrapper.querySelector(".gdl-tech");
      const heading = root().querySelector("h1");
      equal(selectionText(region), text);
      Object.defineProperty(region, "scrollTop", { writable: true, value: 19 });
      store.event("tauri://drag-enter", {});
      await settled();
      assert(root().querySelector("h1") !== heading, "The changed page did not redraw");
      assert(root().querySelector("[data-copy-details]") === wrapper, "The copy instruction or floor was replaced");
      assert(wrapper.querySelector(".gdl-tech") === region, "The selected diagnostic node was replaced");
      equal(region.textContent, text);
      equal(selectionText(region), text);
      equal(region.scrollTop, 19);
      assert(document.activeElement === region, "Manual-copy focus was lost");
      assert(wrapper.textContent.includes(words("common.copyManually")), "Manual-copy instructions disappeared");
      await copyDetails("new synthetic diagnostic");
      equal(root().querySelectorAll("[data-copy-details]").length, 1);
      equal(selectionText(root().querySelector("[data-copy-details] .gdl-tech")), "new synthetic diagnostic");
      router.go("w1");
      equal(root().querySelector("[data-copy-details]"), null);
    } finally { window.getSelection().removeAllRanges(); await window.gdlCheck.show(base); }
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

window.gdlPageTestGroups.push(async ({ test, equal, assert, dom, taskTurn }) => {
  const [store, router, ipc, updates, changes] = await Promise.all([
    import(new URL("js/store.js", location.href)),
    import(new URL("js/router.js", location.href)),
    import(new URL("js/ipc.js", location.href)),
    import(new URL("js/pages/w8.js", location.href)),
    import(new URL("js/components/notes.js", location.href)),
  ]);
  const states = await ipc.call("selfcheck_states");
  const welcome = states.find(view => view.id === "w1");
  const copy = value => JSON.parse(JSON.stringify(value));
  const root = () => document.getElementById("gdl-root");
  const words = (key, args = {}) => dom.say(dom.el("span"), key, args).textContent;
  const settled = taskTurn;
  function live(view) {
    const plan = view.updatePlan;
    return { folder: view.folder.path, installed: view.folder.inspection.installation.version,
      running: view.session.launcher.version, checkedAt: null, kept: true, rateLimitedUntil: null, error: null,
      offer: { ...plan.source, version: plan.to, date: view.notes?.date } };
  }
  async function controlled(id, answer, task) {
    const view = copy(states.find(value => value.id === id));
    await window.gdlCheck.show(view);
    router.go("w1");
    store.set({ update: live(view) });
    const calls = [];
    const routes = [];
    const controller = updates.createController({ checking: false, alert: () => {},
      bridge: { call: async (name, args) => { calls.push({ name, args }); return answer(name, args, view); },
        channel: onmessage => ({ onmessage }) }, navigate: (id, params) => routes.push({ id, params }) });
    try { await task({ controller, calls, routes, view }); }
    finally { controller.dispose(); await window.gdlCheck.show(welcome); }
  }

  await test("updates.the_three_sources_render_without_native_work", async () => {
    const before = ipc.calls().length;
    for (const [id, key] of [["w8", "page.w8.download"], ["w8-bundled", "page.w8.fromFile"],
      ["w8-offered", "page.w8.fromOffered"]]) {
      const view = states.find(value => value.id === id);
      await window.gdlCheck.show(view);
      equal(ipc.calls().length, before);
      equal(root().querySelectorAll("h1").length, 1);
      equal(root().querySelectorAll(".is-sel").length, 1);
      assert(root().querySelector('[data-focus="w8-update"]').classList.contains("is-sel"), "Update lost selection");
      assert(root().textContent.includes(words("page.w8.version", { version: dom.A.version(view.updatePlan.to) })), "The offered version is absent");
      assert(root().textContent.includes(words(key, { size: dom.A.bytes(view.updatePlan.source.downloadBytes, "windows-x64") })), "The source was misreported");
      assert(root().textContent.includes(words("page.w8.date", { date: dom.A.date(view.notes.date) })), "The release date is absent");
      equal(window.gdlCheck.missingStrings(), []);
      const audit = window.gdlCheck.audit();
      equal(audit.wordsWithoutFloor, []);
      equal(audit.scrollingFloors, []);
      equal(audit.stackedFloors, []);
    }
  });

  await test("updates.notes_are_named_plain_text_lists", () => {
    const supplied = { added: ["A <synthetic> & addition 2", "Another addition"], fixed: ["A correction"] };
    const node = changes.notes(supplied);
    equal(node.tagName, "SECTION");
    equal([...node.querySelectorAll("li > :last-child")].map(text => text.textContent), [...supplied.added, ...supplied.fixed]);
    for (const marker of node.querySelectorAll("li > :first-child")) {
      equal(marker.textContent, "·");
      equal(marker.getAttribute("aria-hidden"), "true");
      assert(marker.classList.contains("gdl-figs"), "A note marker lost the figures face");
    }
    assert([...node.querySelectorAll("ul")].every(list => list.classList.contains("gdl-small")), "Notes lost small print");
    equal(node.querySelector("synthetic"), null);
    equal([...node.querySelectorAll("ul")].map(list => list.getAttribute("role")), ["list", "list"]);
    equal([...node.querySelectorAll("h2 .gdl-marble")].map(heading => heading.textContent),
      [words("page.w8.added"), words("page.w8.fixed")]);
  });

  await test("updates.preview_update_records_its_plan_without_starting_native_work", async () => {
    for (const id of ["w8", "w8-bundled", "w8-offered"]) {
      const view = states.find(value => value.id === id);
      await window.gdlCheck.show(view);
      const before = ipc.calls().length;
      root().querySelector('[data-focus="w8-update"]').click();
      await settled();
      equal(ipc.calls().slice(before), [{ name: "plan_update", args: {
        folder: view.folder.path, from: id === "w8-offered" ? "offered" : "auto",
      } }]);
      equal(router.current().id, "w8");
      equal(store.state.job, null);
    }
  });

  await test("updates.empty_loading_and_failed_notes_are_distinct", () => {
    for (const [status, key] of [["ready", "page.w8.noNotes"], ["reading", "page.w8.reading"], ["failed", "page.w8.notesFailed"]]) {
      const node = changes.notes({ added: [], fixed: [] }, { status });
      equal(node.textContent, words(key));
      equal(node.querySelectorAll("ul").length, 0);
    }
    equal(changes.notes({ added: ["One addition"], fixed: [] }).querySelectorAll("h2").length, 1);
  });

  await test("updates.a_live_page_never_uses_a_preview_plan_as_its_offer", async () => {
    const view = copy(states.find(value => value.id === "w8"));
    await window.gdlCheck.show(view);
    router.go("w1");
    const page = updates.render({ ...store.state, checking: false, bridge: {}, navigate: () => {} });
    try { equal(page.acts.querySelector('[data-focus="w8-update"]'), null); }
    finally { page.leave(); await window.gdlCheck.show(welcome); }
  });
  await test("updates.a_missing_offer_reports_the_check_without_inventing_a_release", async () => {
    const view = copy(states.find(value => value.id === "w8"));
    for (const checking of [true, false]) {
      await window.gdlCheck.show(view); router.go("w1");
      store.set({ update: checking ? null : { ...live(view), offer: { kind: "none" } } });
      const page = updates.render({ ...store.state, checking: false, bridge: {}, navigate: () => {} });
      try {
        assert(page.body.textContent.includes(words(checking ? "page.w5.status.checking" : "page.w5.status.upToDate")),
          "A missing offer was described as a release");
        equal(page.acts.querySelector('[data-focus="w8-update"]'), null);
        equal(page.body.querySelector(".gdl-notes-section"), null);
      } finally { page.leave(); }
    }
    await window.gdlCheck.show(welcome);
  });

  await test("updates.release_notes_are_read_for_the_exact_version", async () => {
    let finish;
    await controlled("w8", () => new Promise(resolve => { finish = resolve; }), async ({ controller, calls, view }) => {
      store.set({ notes: null });
      const pending = controller.readNotes();
      equal(controller.snapshot().notesStatus, "reading");
      equal(calls, [{ name: "release_notes", args: { version: view.updatePlan.to, cachedOnly: false } }]);
      finish(copy(view.notes));
      await pending;
      equal(controller.snapshot().notesStatus, "ready");
      equal(store.state.notes, view.notes);
    });
  });

  await test("updates.local_offers_read_only_matching_native_cached_notes", async () => {
    for (const id of ["w8-bundled", "w8-offered"]) {
      await controlled(id, (name, args, view) => copy(view.notes), async ({ controller, calls, view }) => {
        store.set({ notes: null });
        await controller.readNotes();
        equal(calls, [{ name: "release_notes", args: { version: view.updatePlan.to, cachedOnly: true } }]);
        equal(store.state.notes, view.notes);
        equal(controller.snapshot().notesStatus, "ready");
        await controller.readNotes();
        equal(calls.length, 1);
      });
    }
  });

  await test("updates.a_local_cache_miss_is_no_notes_without_a_feed_check", async () => {
    for (const id of ["w8-bundled", "w8-offered"]) {
      await controlled(id, () => null, async ({ controller, calls, view }) => {
        store.set({ notes: { ...copy(view.notes), version: "0.0.0" } });
        await controller.readNotes();
        equal(calls, [{ name: "release_notes", args: { version: view.updatePlan.to, cachedOnly: true } }]);
        equal(controller.snapshot().notesStatus, "ready");
        equal(store.state.notes.version, "0.0.0");
        const page = updates.render({ ...store.state, checking: false, bridge: {}, navigate: () => {} });
        try {
          assert(page.body.textContent.includes(words("page.w8.noNotes")), "A cache miss was reported as failed notes");
          equal(page.body.querySelectorAll(".gdl-notes-section li").length, 0);
        } finally { page.leave(); }
      });
    }
  });

  await test("updates.late_cached_notes_keep_their_offer_and_page_owner", async () => {
    for (const id of ["w8-bundled", "w8-offered"]) {
      for (const leave of [false, true]) {
        let finish;
        await controlled(id, () => new Promise(resolve => { finish = resolve; }), async ({ controller, view }) => {
          store.set({ notes: null });
          const pending = controller.readNotes();
          if (leave) controller.dispose();
          else store.set({ update: { ...store.state.update, offer: { ...store.state.update.offer, version: "1.0.2" } } });
          finish(copy(view.notes));
          await pending;
          equal(store.state.notes, null);
        });
      }
    }
  });

  await test("updates.failed_or_mismatched_note_reads_are_not_empty_changes", async () => {
    for (const throws of [false, true]) {
      await controlled("w8", () => {
        if (throws) throw new Error("synthetic note refusal");
        return { version: "0.0.0", added: [], fixed: [], date: null };
      }, async ({ controller }) => {
        store.set({ notes: null });
        await controller.readNotes();
        equal(controller.snapshot().notesStatus, "failed");
        equal(store.state.notes, null);
      });
    }
  });

  await test("updates.late_notes_cannot_replace_a_new_offer_or_another_page", async () => {
    for (const leave of [false, true]) {
      let finish;
      await controlled("w8", () => new Promise(resolve => { finish = resolve; }), async ({ controller, view }) => {
        store.set({ notes: null });
        const pending = controller.readNotes();
        if (leave) controller.dispose();
        else store.set({ update: { ...store.state.update, offer: { ...store.state.update.offer, version: "1.0.2" } } });
        finish(copy(view.notes));
        await pending;
        equal(store.state.notes, null);
      });
    }
  });

  await test("updates.an_update_plans_the_displayed_source_and_buffers_early_events", async () => {
    for (const id of ["w8", "w8-bundled", "w8-offered"]) {
      await controlled(id, (name, args, view) => {
        if (name === "plan_update") return copy(view.updatePlan);
        if (name === "job_start") {
          args.events.onmessage({ kind: "started", jobId: "j-update", job: "update", progress: "phase", phases: view.updatePlan.phases });
          args.events.onmessage({ kind: "phase", id: "checkInstalled", cancellable: true, unit: "none" });
          return { jobId: "j-update" };
        }
        throw new Error(`Unexpected ${name}`);
      }, async ({ controller, calls, routes, view }) => {
        await controller.start();
        equal(calls.map(call => call.name), ["plan_update", "job_start"]);
        equal(calls[0].args, { folder: view.folder.path, from: id === "w8-offered" ? "offered" : "auto" });
        equal(calls[1].args.planId, view.updatePlan.planId);
        equal(store.state.job.jobId, "j-update");
        equal(store.state.job.folder, view.updatePlan.folder);
        equal(store.state.job.phase.id, "checkInstalled");
        equal(store.state.job.from, "w8");
        equal(routes.map(route => route.id), ["w3"]);
      });
    }
  });

  await test("updates.a_pending_plan_blocks_duplicate_starts_and_late_plans_do_not_start", async () => {
    let finish;
    await controlled("w8", () => new Promise(resolve => { finish = resolve; }), async ({ controller, calls, view }) => {
      const pending = controller.start();
      await controller.start();
      equal(calls.map(call => call.name), ["plan_update"]);
      controller.dispose();
      finish(copy(view.updatePlan));
      await pending;
      equal(calls.map(call => call.name), ["plan_update"]);
    });
  });

  await test("updates.a_changed_plan_requires_a_fresh_confirmation", async () => {
    await controlled("w8", (name, args, view) => {
      if (name === "plan_update") return { ...copy(view.updatePlan), to: "1.0.2" };
      if (name === "update_check") return { ...live(view), offer: { ...live(view).offer, version: "1.0.2" } };
      if (name === "release_notes") return { version: "1.0.2", date: null, added: [], fixed: [] };
      throw new Error("A changed plan was started");
    }, async ({ controller, calls, routes }) => {
      await controller.start();
      equal(calls.map(call => call.name), ["plan_update", "update_check", "release_notes"]);
      equal(routes, []);
      equal(store.state.update.offer.version, "1.0.2");
    });
  });

  await test("updates.accepted_work_keeps_its_channel_after_leaving", async () => {
    let finish;
    let channel;
    await controlled("w8", (name, args, view) => {
      if (name === "plan_update") return copy(view.updatePlan);
      channel = args.events;
      return new Promise(resolve => { finish = resolve; });
    }, async ({ controller, routes }) => {
      const pending = controller.start();
      await settled();
      controller.dispose();
      channel.onmessage({ kind: "started", jobId: "j-accepted", job: "update", progress: "phase", phases: [] });
      finish({ jobId: "j-accepted" });
      await pending;
      equal(store.state.job.jobId, "j-accepted");
      equal(routes.map(route => route.id), ["w3"]);
    });
  });

  await test("updates.a_plan_refusal_keeps_its_error_and_retry_replans", async () => {
    const failure = { code: "space.insufficient", rule: "space", args: { needed: 2, available: 1 },
      actions: ["retry", "copyDetails"], detail: "synthetic refusal" };
    let attempts = 0;
    await controlled("w8", (name, args, view) => {
      if (name === "plan_update") { if (++attempts === 1) throw failure; return copy(view.updatePlan); }
      return { jobId: "j-retried" };
    }, async ({ controller, calls }) => {
      await controller.start();
      equal(controller.snapshot().error, failure);
      equal(controller.snapshot().pending, false);
      await controller.action("retry", failure);
      equal(calls.map(call => call.name), ["plan_update", "plan_update", "job_start"]);
    });
  });

  await test("updates.later_never_starts_work", async () => {
    await controlled("w8", () => { throw new Error("Later called native work"); }, async ({ controller, calls, routes }) => {
      controller.later();
      equal(calls, []);
      equal(routes.map(route => route.id), ["w5"]);
    });
  });

  await test("updates.escape_and_back_are_later_and_release_the_listener", async () => {
    const view = states.find(value => value.id === "w8");
    const before = ipc.calls().length;
    await window.gdlCheck.show(view);
    window.dispatchEvent(new KeyboardEvent("keydown", { key: "Escape", cancelable: true }));
    equal(router.current().id, "w5");
    router.go("w1");
    window.dispatchEvent(new KeyboardEvent("keydown", { key: "Escape", cancelable: true }));
    equal(router.current().id, "w1");
    await window.gdlCheck.show(view);
    root().querySelector('[data-focus="back"]').click();
    equal(router.current().id, "w5");
    equal(ipc.calls().length, before);
  });

  await test("updates.check_retries_clear_their_error_without_hiding_a_newer_answer", async () => {
    const failure = { code: "net.failed", rule: "request", args: {}, actions: ["retry", "copyDetails"], detail: "synthetic" };
    let attempts = 0;
    await controlled("w8", (name, args, view) => {
      if (++attempts === 1) throw failure;
      return live(view);
    }, async ({ controller, calls }) => {
      await controller.check(); equal(controller.snapshot().error, failure);
      await controller.action("retry", failure); equal(controller.snapshot().error, null);
      equal(calls.map(call => call.name), ["update_check", "update_check"]);
    });
  });

  await test("updates.returning_from_about_never_repeats_a_folder_continuation", async () => {
    const view = copy(states.find(value => value.id === "w8"));
    await window.gdlCheck.show(view); router.go("w1");
    store.set({ update: live(view) });
    const calls = [];
    const bridge = { call: async name => { calls.push(name); return { chosen: null, found: null }; } };
    const params = { action: "chooseFolder" };
    try {
      for (let visit = 0; visit < 2; visit += 1) {
        const controller = updates.createController({ bridge, checking: false, alert: () => {}, navigate: () => {} });
        try { controller.mount(params); await settled(); } finally { controller.dispose(); }
      }
      equal(calls, ["install_locate"]);
    } finally { await window.gdlCheck.show(welcome); }
  });

  await test("updates.an_empty_folder_choice_is_answered_on_the_page", async () => {
    const view = copy(states.find(value => value.id === "w8"));
    const chosen = "/synthetic/<empty> folder";
    const refusal = { code: "journal.unreadable", rule: "journal", args: {}, actions: ["chooseFolder", "copyDetails"],
      detail: "synthetic" };
    const calls = [], routes = [];
    const bridge = { channel: onmessage => ({ onmessage }), call: async (name, args) => {
      calls.push({ name, args });
      if (name === "plan_update") throw refusal;
      if (name === "install_locate") return { chosen, found: null };
      throw new Error(`Unexpected ${name}`);
    } };
    const control = id => root().querySelector(`[data-focus="${id}"]`);
    await window.gdlCheck.show(view);
    const unregister = router.register("updates-locate-test", { ...updates,
      render: context => ({ ...updates.render({ ...context, checking: true, bridge, alert: () => {},
        navigate: (id, params) => routes.push({ id, params }) }), id: "updates-locate-test" }) });
    try {
      router.go("updates-locate-test");
      await settled();
      control("w8-update").click();
      await settled();
      control("w8-error-chooseFolder").click();
      await settled();
      equal(calls.map(call => call.name), ["plan_update", "install_locate"]);
      equal(routes, []);
      assert(root().textContent.includes(words("common.locate.none", { folder: dom.A.path(chosen) })),
        "The empty folder choice was not answered on the update page");
      assert(control("w8-error-chooseFolder"), "The refusal left with its folder choice");
      equal(store.state.ui.locate, null);
      equal(window.gdlCheck.audit().wordsWithoutFloor, []);
      control("w8-install-there").click();
      await settled();
      equal(calls.length, 2);
      equal([store.state.install.folder, store.state.install.status, store.state.install.plan], [chosen, null, null]);
      equal(routes.map(route => route.id), ["w2"]);
    } finally {
      router.go("w1");
      unregister();
      await window.gdlCheck.show(welcome);
    }
  });

  await test("updates.choosing_another_folder_uses_the_native_locate_result", async () => {
    const failure = { code: "journal.unreadable", rule: "journal", args: {}, actions: ["chooseFolder"], detail: "synthetic" };
    await controlled("w8", (name, args, view) => ({ chosen: "/synthetic/other", found: { ...copy(view.folder), path: "/synthetic/other" } }),
      async ({ controller, calls, routes }) => {
        await controller.action("chooseFolder", failure);
        equal(calls.map(call => call.name), ["install_locate"]);
        equal(store.state.folder.path, "/synthetic/other");
        equal(routes.map(route => route.id), ["w5"]);
      });
  });
  await window.gdlCheck.show(welcome);
});

window.gdlPageTestGroups.push(async ({ test, equal, assert, dom, taskTurn, selectionText }) => {
  const [store, router, ipc, folders, stopped] = await Promise.all([
    import(new URL("js/store.js", location.href)),
    import(new URL("js/router.js", location.href)),
    import(new URL("js/ipc.js", location.href)),
    import(new URL("js/pages/w14.js", location.href)),
    import(new URL("js/pages/w15a.js", location.href)),
  ]);
  const states = await ipc.call("selfcheck_states");
  const fixture = id => states.find(view => view.id === id);
  const copy = value => JSON.parse(JSON.stringify(value));
  const root = () => document.getElementById("gdl-root");
  const settled = taskTurn;
  const words = (key, args = {}) => dom.say(dom.el("span"), key, args).textContent;
  const named = (key, host = root()) => [...host.querySelectorAll("button")].find(node =>
    (node.getAttribute("aria-label") ?? node.querySelector(".gdl-label")?.textContent ?? node.textContent) === words(key));
  const visible = node => {
    for (let ancestor = node; ancestor; ancestor = ancestor.parentElement) if (ancestor.hidden) return false;
    return true;
  };
  const technical = key => [...root().querySelectorAll(".gdl-tech")]
    .find(node => node.getAttribute("aria-label") === words(key));

  /** Keeps the live controller isolated from the router's preview-only controller. */
  async function controlled(module, supplied, answer, task, options = {}) {
    const view = copy(typeof supplied === "string" ? fixture(supplied) : supplied);
    await window.gdlCheck.show(view);
    router.go("w1");
    const calls = [];
    const routes = [];
    const scheduled = [];
    const cancelled = [];
    const bridge = { call: async (name, args) => {
      calls.push({ name, args });
      return answer(name, args, view);
    } };
    const controller = module.createController({ bridge, checking: false,
      navigate: (id, params) => routes.push({ id, params }),
      schedule: (callback, delay) => {
        const timer = { callback, delay };
        scheduled.push(timer);
        return timer;
      },
      cancel: timer => cancelled.push(timer), ...options });
    try { await task({ controller, calls, routes, scheduled, cancelled, view, bridge }); }
    finally { controller.dispose(); await window.gdlCheck.show(fixture("w1")); }
  }

  /** Real rendered actions use synthetic replies and never touch native paths. */
  async function mounted(module, supplied, answer, task) {
    const view = copy(typeof supplied === "string" ? fixture(supplied) : supplied);
    await window.gdlCheck.show(view);
    router.go("w1");
    const calls = [];
    const routes = [];
    const bridge = { call: async (name, args) => {
      calls.push({ name, args });
      return answer(name, args, view);
    } };
    const unregister = router.register("folder-game-actions-test", { ...module,
      render: context => ({ ...module.render({ ...context, checking: true, bridge,
        navigate: (id, params) => routes.push({ id, params }) }), id: "folder-game-actions-test" }) });
    try {
      router.go("folder-game-actions-test");
      await settled();
      await task({ calls, routes, view });
    } finally {
      router.go("w1");
      unregister();
      await window.gdlCheck.show(fixture("w1"));
    }
  }

  await test("problem_and_game.every_supplied_state_has_named_floored_words_without_native_work", async () => {
    const before = ipc.calls().length;
    const views = states.filter(view => ["W14", "W15a"].includes(view.page));
    equal(views.filter(view => view.page === "W14").length, 12);
    equal(views.filter(view => view.page === "W15a").length, 2);
    for (const view of views) {
      await window.gdlCheck.show(view);
      equal(ipc.calls().length, before);
      equal(root().querySelectorAll("h1").length, 1);
      assert(root().querySelectorAll(".is-sel").length <= 1, `${view.id} selected more than one action`);
      equal(window.gdlCheck.missingStrings(), []);
      const audit = window.gdlCheck.audit();
      equal(audit.wordsWithoutFloor, []);
      equal(audit.scrollingFloors, []);
      equal(audit.stackedFloors, []);
      equal(audit.references, []);
    }
  });

  await test("problem.the_folder_actions_are_the_supplied_order_and_play_is_conditional", async () => {
    for (const view of states.filter(value => value.page === "W14")) {
      await window.gdlCheck.show(view);
      const folder = view.folder ?? view.session.start;
      const actions = folder.problem.actions;
      const shown = [...root().querySelectorAll(".gdl-error button .gdl-label")]
        .map(node => node.textContent).filter(value => value !== words("common.details"));
      equal(shown, actions.map(action => words(`action.${action}`)));
      equal(root().textContent.includes(words("page.w14.playStillWorks")), folder.canPlay);
      assert([...root().querySelectorAll(".gdl-path")].some(node => node.textContent === folder.path),
        `${view.id} changed the folder path`);
      if (actions.length) assert(named(`action.${actions[0]}`).classList.contains("is-sel"),
        `${view.id} did not select its native primary action`);
    }
  });

  await test("problem.a_read_only_problem_never_claims_changes", async () => {
    const view = copy(fixture("w14-receiptInvalid"));
    view.folder.problem.changes = "rolledBack";
    await window.gdlCheck.show(view);
    assert(!root().textContent.includes(words("changes.rolledBack")), "The folder inspection claimed a rollback");
    equal(store.state.folder.problem.changes, "rolledBack");
  });

  await test("problem.inspection_details_keep_every_native_field_as_plain_text", async () => {
    const view = copy(fixture("w14-newerLauncher"));
    Object.assign(view.folder.inspection, {
      detail: "synthetic <detail> & refusal", journals: ["synthetic-journal.json"],
      unknownNames: ["synthetic-unknown.bin"], otherInstallerMarkers: ["synthetic-marker"],
      expansionJobs: ["n64"],
    });
    await window.gdlCheck.show(view);
    const region = technical("page.w14.inspection");
    assert(region, "The inspection has no separately named technical region");
    equal(region.getAttribute("role"), "region");
    equal(region.tabIndex, 0);
    assert(!visible(region), "The inspection opened before Details was chosen");
    for (const value of [view.folder.inspection.state, view.folder.inspection.detail,
      ...view.folder.inspection.journals, ...view.folder.inspection.unknownNames,
      ...Object.values(view.folder.inspection.installation).filter(value => typeof value === "string")]) {
      assert(region.textContent.includes(value), `The inspection lost ${value}`);
    }
    equal(region.querySelector("detail"), null);
    const disclosure = [...root().querySelectorAll("button[aria-controls]")].find(button =>
      document.getElementById(button.getAttribute("aria-controls"))?.contains(region));
    assert(disclosure, "No Details control owns the inspection");
    disclosure.click();
    equal(disclosure.getAttribute("aria-expanded"), "true");
    assert(visible(region), "Details did not reveal the inspection");
  });

  await test("problem.only_retrying_folders_promise_periodic_reads", async () => {
    for (const view of states.filter(value => value.page === "W14")) {
      await window.gdlCheck.show(view);
      equal(root().textContent.includes(words("page.w14.retrying")), Boolean(view.folder.retryAfterMs));
    }
  });

  await test("problem.a_same_answer_preserves_the_folder_and_selected_details", async () => {
    await mounted(folders, "w14-missingDrive", (name, args, view) => copy(view.folder), async () => {
      const region = technical("page.w14.inspection");
      const disclosure = [...root().querySelectorAll("button[aria-controls]")].find(button =>
        document.getElementById(button.getAttribute("aria-controls"))?.contains(region));
      disclosure.click();
      const heading = root().querySelector("h1");
      const folder = store.state.folder;
      const text = region.textContent;
      assert(text.length > 0, "The inspection has no text to select");
      window.getSelection().selectAllChildren(region);
      equal(selectionText(region), text);
      named("action.retry").click();
      await settled();
      equal(store.state.folder, folder);
      assert(store.state.folder === folder, "An unchanged retry replaced its folder object");
      assert(root().querySelector("h1") === heading, "An unchanged retry rebuilt the heading");
      assert(technical("page.w14.inspection") === region, "An unchanged retry rebuilt selected details");
      equal(selectionText(region), text);
      window.getSelection().removeAllRanges();
    });
  });

  await test("problem.retry_ignores_changes_outside_the_mode_and_problem", async () => {
    await controlled(folders, "w14-missingDrive", (name, args, view) => ({ ...copy(view.folder),
      inspection: { ...copy(view.folder.inspection), detail: "a fresh diagnostic only" } }),
    async ({ controller, calls, view }) => {
      const original = store.state.folder;
      await controller.refresh();
      assert(store.state.folder === original, "A diagnostic-only answer rebuilt the folder view");
      equal(calls, [{ name: "folder_open", args: { path: view.folder.path, purpose: "installation" } }]);
    });
  });

  await test("problem.a_changed_problem_is_published_without_leaving_the_problem_page", async () => {
    await controlled(folders, "w14-missingDrive", (name, args, view) => ({ ...copy(view.folder),
      problem: { ...copy(view.folder.problem), detail: "the next synthetic refusal" } }),
    async ({ controller, routes }) => {
      await controller.refresh();
      equal(store.state.folder.problem.detail, "the next synthetic refusal");
      equal(routes, []);
    });
  });

  await test("problem.a_recovered_folder_routes_once_to_its_native_mode", async () => {
    for (const [mode, destination] of [["launch", "w5"], ["update", "w5"], ["olderLauncher", "w5"],
      ["recover", "w13"], ["install", "w1"]]) {
      await controlled(folders, "w14-missingDrive", (name, args, view) => ({ ...copy(view.folder), mode, problem: null }),
        async ({ controller, routes }) => {
          await controller.start();
          await controller.refresh();
          await settled();
          equal(store.state.folder.mode, mode);
          equal(routes.map(route => route.id), [destination]);
        });
    }
  });

  await test("problem.polling_uses_the_native_delay_and_stops_on_disposal", async () => {
    await controlled(folders, "w14-missingDrive", (name, args, view) => copy(view.folder),
      async ({ controller, calls, scheduled, cancelled, view }) => {
        await controller.start();
        await controller.start();
        equal(calls, []);
        equal(scheduled.map(timer => timer.delay), [view.folder.retryAfterMs]);
        scheduled[0].callback();
        await settled();
        equal(calls.length, 1);
        equal(scheduled.length, 2);
        controller.dispose();
        assert(cancelled.includes(scheduled[1]), "The current retry timer survived page disposal");
        scheduled[1].callback();
        await settled();
        equal(calls.length, 1);
      });
  });

  await test("problem.preview_and_nonretrying_folders_start_no_poll", async () => {
    for (const [id, checking] of [["w14-missingDrive", true], ["w14-receiptInvalid", false]]) {
      await controlled(folders, id, () => { throw new Error("An inactive retry read native state"); },
        async ({ controller, calls, scheduled }) => {
          await controller.start();
          equal(calls, []);
          equal(scheduled, []);
        }, { checking });
    }
  });

  await test("problem.a_late_retry_cannot_replace_a_new_folder_or_a_closed_page", async () => {
    for (const leave of [false, true]) {
      let finish;
      await controlled(folders, "w14-missingDrive", () => new Promise(resolve => { finish = resolve; }),
        async ({ controller, view, routes }) => {
          const pending = controller.refresh();
          const kept = leave ? store.state.folder : { ...copy(view.folder), path: "/synthetic/elsewhere" };
          if (leave) controller.dispose(); else store.set({ folder: kept });
          finish({ ...copy(view.folder), mode: "launch", problem: null });
          await pending;
          equal(store.state.folder, kept);
          equal(routes, []);
        });
    }
  });

  await test("problem.retry_failures_keep_their_problem_and_retry_the_same_read", async () => {
    const error = { code: "io.failed", rule: "io", args: { path: "/synthetic/folder" },
      actions: ["retry", "copyDetails"], detail: "synthetic read refused" };
    let attempts = 0;
    await controlled(folders, "w14-missingDrive", (name, args, view) => {
      if (++attempts === 1) throw error;
      return copy(view.folder);
    }, async ({ controller, calls }) => {
      await controller.refresh();
      equal(controller.snapshot().error, error);
      await controller.action("retry", error);
      equal(calls.map(call => call.name), ["folder_open", "folder_open"]);
      equal(controller.snapshot().error, null);
    });
  });

  await test("problem.a_focus_refresh_supersedes_a_pending_retry_success_and_failure", async () => {
    for (const failure of [false, true]) {
      let finish;
      let refuse;
      await controlled(folders, "w14-missingDrive", () => new Promise((resolve, reject) => {
        finish = resolve; refuse = reject;
      }), async ({ controller, view, routes }) => {
        const pending = controller.refresh();
        const newer = { ...copy(view.folder), problem: { ...copy(view.folder.problem), detail: "the newer focus refusal" } };
        store.set({ folder: newer });
        if (failure) refuse({ ...copy(view.folder.problem), detail: "the superseded retry failed" });
        else finish({ ...copy(view.folder), mode: "launch", problem: null });
        await pending;
        assert(store.state.folder === newer, "A late retry replaced the focus refresh");
        equal(controller.snapshot().error, null);
        equal(routes, []);
      });
    }
  });

  await test("problem.only_the_latest_concurrent_retry_can_publish_or_fail", async () => {
    for (const failure of [false, true]) {
      const answers = [];
      await controlled(folders, "w14-missingDrive", () => new Promise((resolve, reject) => answers.push({ resolve, reject })),
        async ({ controller, view }) => {
          const first = controller.refresh();
          const second = controller.refresh();
          equal(answers.length, 2);
          answers[1].resolve(copy(view.folder));
          await second;
          if (failure) answers[0].reject({ ...copy(view.folder.problem), detail: "the earlier read failed" });
          else answers[0].resolve({ ...copy(view.folder), problem: { ...copy(view.folder.problem), detail: "the earlier answer" } });
          await first;
          equal(store.state.folder.problem, view.folder.problem);
          equal(controller.snapshot().error, null);
        });
    }
  });

  await test("problem.a_focus_refresh_stops_the_retry_timer_when_retrying_ends", async () => {
    await controlled(folders, "w14-missingDrive", () => { throw new Error("The cancelled retry was read"); },
      async ({ controller, scheduled, cancelled, calls, view }) => {
        controller.start();
        equal(scheduled.length, 1);
        store.set({ folder: { ...copy(view.folder), retryAfterMs: null,
          problem: { ...copy(view.folder.problem), detail: "the final synthetic refusal" } } });
        await settled();
        assert(cancelled.includes(scheduled[0]), "A stopped retry left its timer armed");
        equal(calls, []);
        equal(scheduled.length, 1);
      });
  });

  await test("problem.a_focus_refresh_to_home_routes_once_and_cancels_the_timer", async () => {
    await controlled(folders, "w14-missingDrive", () => { throw new Error("A disposed retry was read"); },
      async ({ controller, scheduled, cancelled, routes, view }) => {
        controller.start();
        store.set({ folder: { ...copy(view.folder), mode: "launch", problem: null, retryAfterMs: null } });
        await settled();
        equal(routes.map(route => route.id), ["w5"]);
        assert(cancelled.includes(scheduled[0]), "The routed page kept its old timer");
        store.set({});
        await settled();
        equal(routes.map(route => route.id), ["w5"]);
      });
  });

  await test("problem.locate_cancellation_keeps_the_folder_and_the_page", async () => {
    await controlled(folders, "w14-missingDrive", () => ({ chosen: null, found: null }),
      async ({ controller, calls, routes }) => {
        const original = store.state.folder;
        await controller.locate();
        equal(calls.map(call => call.name), ["install_locate"]);
        assert(store.state.folder === original, "Cancelling the chooser changed the folder");
        equal(routes, []);
      });
  });

  await test("problem.locate_routes_the_exact_native_found_folder", async () => {
    const found = { ...copy(fixture("w5-launch").folder), path: "/synthetic/chosen/installation" };
    await controlled(folders, "w14-missingDrive", () => ({ chosen: "/synthetic/chosen", found }),
      async ({ controller, calls, routes }) => {
        await controller.locate();
        equal(calls.map(call => call.name), ["install_locate"]);
        equal(store.state.folder, found);
        equal(routes.map(route => route.id), ["w5"]);
      });
  });

  await test("problem.locate_without_an_installation_requires_the_install_there_choice", async () => {
    const located = { chosen: "/synthetic/empty", found: null };
    await controlled(folders, "w14-missingDrive", () => located,
      async ({ controller, calls, routes }) => {
        const original = store.state.folder;
        await controller.locate();
        equal(store.state.ui.locate, located);
        assert(store.state.folder === original, "An empty locate result became an installation");
        equal(routes, []);
        await controller.install(located.chosen);
        equal(calls.map(call => call.name), ["install_locate"]);
        equal(store.state.install.folder, located.chosen);
        equal(store.state.install.status, null);
        equal(store.state.install.plan, null);
        equal(routes.map(route => route.id), ["w2"]);
      });
  });

  await test("problem.the_empty_locate_state_offers_its_exact_folder", async () => {
    await mounted(folders, "w14-locate-none", () => { throw new Error("Install there resolved another path"); },
      async ({ calls, routes, view }) => {
        const button = named("page.w14.installThere");
        assert(button, "The empty locate result has no Install there choice");
        button.click();
        await settled();
        equal(calls, []);
        equal(store.state.install.folder, view.locate.chosen);
        equal(routes.map(route => route.id), ["w2"]);
      });
  });

  await test("problem.the_default_folder_action_uses_the_native_suggestion", async () => {
    await controlled(folders, "w14-otherInstaller", () => ({ path: "/synthetic/default" }),
      async ({ controller, calls, routes, view }) => {
        await controller.action("useDefaultFolder", view.folder.problem);
        equal(calls.map(call => call.name), ["install_default"]);
        equal(store.state.install.folder, "/synthetic/default");
        equal(routes.map(route => route.id), ["w2"]);
      });
  });

  await test("problem.polling_keeps_an_unrelated_failure_and_retry_repeats_its_operation", async () => {
    const failure = { code: "io.failed", rule: "io", args: { path: "/synthetic/launcher" },
      actions: ["retry", "copyDetails"], detail: "the synthetic installed launcher did not start" };
    let attempts = 0;
    await controlled(folders, "w14-newerLauncher", (name, args, view) => {
      if (name === "folder_open") return copy(view.folder);
      if (++attempts === 1) throw failure;
      return null;
    }, async ({ controller, calls, view }) => {
      await controller.action("openInstalledLauncher", view.folder.problem);
      equal(controller.snapshot().error, failure);
      await controller.refresh();
      equal(controller.snapshot().error, failure);
      await controller.action("retry", failure);
      equal(calls.map(call => call.name), ["open_installed_launcher", "folder_open", "open_installed_launcher"]);
      equal(controller.snapshot().error, null);
    });
  });

  await test("problem.only_offered_actions_reach_native_commands", async () => {
    await controlled(folders, "w14-newerLauncher", (name, args) => name === "game_launch"
      ? { state: "running", folder: args.folder, pid: 77, startedAt: "synthetic", log: null, exit: null } : null,
    async ({ controller, calls, view }) => {
      await controller.action("chooseFolder", view.folder.problem);
      equal(calls, []);
      await controller.action("openInstalledLauncher", view.folder.problem);
      await controller.action("openReleases", view.folder.problem);
      await controller.action("play", view.folder.problem);
      equal(calls, [
        { name: "open_installed_launcher", args: { folder: view.folder.path } },
        { name: "open_link", args: { id: "releases" } },
        { name: "game_launch", args: { folder: view.folder.path } },
      ]);
      equal(store.state.game.state, "running");
    });
  });

  await test("problem.repeated_actions_describe_the_problem_they_belong_to", async () => {
    const error = { code: "io.failed", rule: "io", args: { path: "/synthetic/folder" },
      actions: ["retry", "copyDetails"], detail: "synthetic read refused" };
    await mounted(folders, "w14-missingDrive", () => { throw error; }, async () => {
      named("action.retry").click();
      await settled();
      equal(root().querySelectorAll(".gdl-error").length, 2);
      for (const block of root().querySelectorAll(".gdl-error")) {
        for (const button of block.querySelectorAll("button")) {
          equal(button.getAttribute("aria-describedby"), `${block.id}-message`);
        }
      }
      equal(window.gdlCheck.audit().duplicateNames, []);
    });
  });

  await test("problem.copy_details_keeps_the_original_native_problem", async () => {
    const container = dom.el("div");
    root().append(container);
    try {
      await controlled(folders, "w14-receiptInvalid", () => null,
        async ({ controller, calls, view }) => {
          root().append(container);
          await controller.action("copyDetails", view.folder.problem, container);
          equal(calls, [{ name: "diagnostics_copy", args: { folder: view.folder.path, lastError: view.folder.problem } }]);
        });
    } finally { container.remove(); }
  });

  await test("stopped.an_exit_shows_its_code_quick_duration_and_exact_log_tail", async () => {
    const view = copy(fixture("w15a"));
    view.game.exit.tail = ["synthetic <script> & line", "another synthetic line"];
    await window.gdlCheck.show(view);
    equal(root().querySelector("h1 .gdl-marble").textContent, words("page.w15a.title"));
    assert(root().textContent.includes(words("error.game.exitedUnexpectedly.body")), "The exit explanation is absent");
    assert(root().textContent.includes(words("page.w15a.code", { code: dom.A.count(view.game.exit.code) })), "The exit code is absent");
    assert(root().textContent.includes(words("page.w15a.quick", { n: dom.A.count(1) })), "A half-second exit was not rounded up");
    const log = technical("page.w15a.log");
    assert(log, "The log tail has no named technical region");
    equal(log.textContent, view.game.exit.tail.join("\n"));
    equal(log.querySelector("script"), null);
    equal(log.tabIndex, 0);
    assert(log.parentElement.classList.contains("gdl-floor"), "The scrolling log has no stationary floor");
    equal(root().querySelector("h2 .gdl-marble").textContent, words("page.w15a.log"));
  });

  await test("stopped.signal_and_zero_code_are_not_confused_with_absence", async () => {
    for (const [code, signal, key, args] of [[0, null, "page.w15a.code", { code: dom.A.count(0) }],
      [null, 15, "page.w15a.signal", { signal: dom.A.count(15) }]]) {
      const view = copy(fixture("w15a"));
      Object.assign(view.game.exit, { code, signal });
      await window.gdlCheck.show(view);
      assert(root().textContent.includes(words(key, args)), `The result lost ${key}`);
      const other = key === "page.w15a.code" ? "page.w15a.signal" : "page.w15a.code";
      assert(!root().textContent.includes(words(other, { code: dom.A.count(0), signal: dom.A.count(15) })),
        "The page reported both a signal and an exit code");
    }
  });

  await test("stopped.the_quick_exit_limit_is_exclusive_and_uses_seconds", async () => {
    for (const [durationMs, quick] of [[0, 0], [1, 1], [1001, 2], [9999, 10], [10000, null]]) {
      const view = copy(fixture("w15a"));
      view.game.exit.durationMs = durationMs;
      await window.gdlCheck.show(view);
      if (quick !== null) assert(root().textContent.includes(words("page.w15a.quick", { n: dom.A.count(quick) })),
        `The ${durationMs} ms exit lost its rounded duration`);
      else assert(!root().textContent.includes(words("page.w15a.quick", { n: dom.A.count(10) })),
        "An exit at ten seconds was called quick");
    }
  });

  await test("stopped.a_failed_start_has_its_own_words_and_no_invented_exit", async () => {
    const view = fixture("w15a-start-failed");
    await window.gdlCheck.show(view);
    assert(root().querySelector("h1").textContent.includes(words("error.game.startFailed.title")),
      "A failed start was titled as a stopped game");
    assert(root().textContent.includes(words("error.game.startFailed.body")), "A failed start lost its explanation");
    assert(root().textContent.includes(words("page.w15a.noLog")), "The absent output is not explained");
    assert(!root().textContent.includes(words("page.w15a.quick", { n: dom.A.count(0) })),
      "A game that never started was said to have stopped after zero seconds");
    equal(named("action.openLog"), undefined);
    const details = [...root().querySelectorAll(".gdl-tech")].find(node =>
      node.textContent.includes(view.game.exit.error.detail));
    assert(details && !visible(details), "The start refusal detail is absent or shown before Details");
  });

  await test("stopped.open_log_is_offered_only_for_a_native_log", async () => {
    for (const log of [null, "/synthetic/log"]) {
      const view = copy(fixture("w15a"));
      view.game.log = log;
      await window.gdlCheck.show(view);
      equal(Boolean(named("action.openLog")), Boolean(log));
      const play = named("page.w15a.playAgain");
      assert(play?.classList.contains("is-sel"), "Play again lost primary selection");
      assert(named("action.copyDetails"), "Copy details is absent");
      equal(technical("page.w15a.log")?.textContent, view.game.exit.tail.join("\n"));
    }
  });

  await test("stopped.play_again_is_the_first_control_after_the_heading", async () => {
    for (const id of ["w15a", "w15a-start-failed"]) {
      await window.gdlCheck.show(fixture(id));
      const heading = root().querySelector("main h1");
      const first = [...root().querySelectorAll("main button, main [tabindex]")]
        .find(node => node.tabIndex >= 0 && !node.disabled && visible(node)
          && heading.compareDocumentPosition(node) & Node.DOCUMENT_POSITION_FOLLOWING);
      assert(first === named("page.w15a.playAgain"), `${id} put a technical region before its primary action`);
    }
  });

  await test("stopped.play_and_log_actions_stay_bound_to_the_games_folder", async () => {
    const view = copy(fixture("w15a"));
    view.game.folder = "/synthetic/game-that-stopped";
    await controlled(stopped, view, (name, args) => name === "game_launch"
      ? { state: "running", folder: args.folder, pid: 81, startedAt: "synthetic", log: "/synthetic/log", exit: null } : null,
    async ({ controller, calls }) => {
      await controller.openLog();
      await controller.play();
      equal(calls, [
        { name: "open_location", args: { kind: "gameLog", folder: view.game.folder } },
        { name: "game_launch", args: { folder: view.game.folder } },
      ]);
      equal(store.state.game.state, "running");
    });
  });

  await test("stopped.pending_play_refuses_duplicates_and_disposal_discards_its_reply", async () => {
    let finish;
    await controlled(stopped, "w15a", () => new Promise(resolve => { finish = resolve; }),
      async ({ controller, calls, view }) => {
        const original = copy(store.state.game);
        const pending = controller.play();
        await controller.play();
        equal(calls.length, 1);
        equal(controller.snapshot().pending, true);
        controller.dispose();
        finish({ state: "running", folder: view.game.folder, pid: 91, startedAt: "synthetic", log: null, exit: null });
        await pending;
        equal(store.state.game, original);
      });
  });

  await test("stopped.an_early_exit_wins_over_the_running_command_reply", async () => {
    let finish;
    await controlled(stopped, "w15a", () => new Promise(resolve => { finish = resolve; }),
      async ({ controller, view }) => {
        const pending = controller.play();
        const ended = { ...copy(view.game), pid: 92, startedAt: "synthetic-new-game" };
        store.event("game-state", ended);
        finish({ ...ended, state: "running", exit: null });
        await pending;
        equal(store.state.game, ended);
      });
  });

  await test("stopped.a_failed_retry_keeps_its_error_and_retry_targets_play", async () => {
    const failure = copy(fixture("w15a-start-failed").game.exit.error);
    let attempts = 0;
    await controlled(stopped, "w15a", (name, args) => {
      if (++attempts === 1) throw failure;
      return { state: "running", folder: args.folder, pid: 93, startedAt: "synthetic", log: null, exit: null };
    }, async ({ controller, calls }) => {
      await controller.play();
      equal(controller.snapshot().error, failure);
      equal(controller.snapshot().pending, false);
      await controller.action("retry", failure);
      equal(calls.map(call => call.name), ["game_launch", "game_launch"]);
      equal(store.state.game.state, "running");
    });
  });

  await test("stopped.play_again_and_open_log_clicks_reach_the_native_commands", async () => {
    await mounted(stopped, "w15a", (name, args) => name === "game_launch"
      ? { state: "running", folder: args.folder, pid: 94, startedAt: "synthetic", log: null, exit: null } : null,
    async ({ calls, view }) => {
      named("action.openLog").click();
      await settled();
      named("page.w15a.playAgain").click();
      await settled();
      equal(calls, [
        { name: "open_location", args: { kind: "gameLog", folder: view.game.folder } },
        { name: "game_launch", args: { folder: view.game.folder } },
      ]);
    });
  });

  await test("stopped.a_failed_new_start_replaces_the_previous_runs_report", async () => {
    const failure = copy(fixture("w15a-start-failed").game.exit.error);
    await mounted(stopped, "w15a", () => { throw failure; }, async ({ calls, view }) => {
      named("page.w15a.playAgain").click();
      await settled();
      equal(calls, [{ name: "game_launch", args: { folder: view.game.folder } }]);
      assert(root().querySelector("h1").textContent.includes(words("error.game.startFailed.title")),
        "The new start failure left the old exit's title");
      assert(root().textContent.includes(words("error.game.startFailed.body")), "The new start failure is not explained");
      assert(!root().textContent.includes(words("page.w15a.code", { code: dom.A.count(view.game.exit.code) })),
        "A refused new start reported the previous run's code");
      assert(!root().textContent.includes(words("page.w15a.quick", { n: dom.A.count(1) })),
        "A refused new start reported the previous run's duration");
      equal(technical("page.w15a.log"), undefined);
      equal(named("action.openLog"), undefined);
      assert(root().textContent.includes(words("page.w15a.noLog")), "The refused start kept the previous log");
      const detail = [...root().querySelectorAll(".gdl-tech")].find(node => node.textContent.includes(failure.detail));
      assert(detail && !visible(detail), "The new start's detail is not under Details");
    });
  });

  await test("stopped.a_native_choose_folder_continuation_uses_the_locate_result", async () => {
    const failure = { code: "game.missing", rule: "gameMissing", args: { executable: "/synthetic/game" },
      actions: ["chooseFolder", "copyDetails"], detail: "the synthetic game was removed" };
    for (const outcome of ["cancel", "found", "empty"]) {
      const found = outcome === "found" ? { ...copy(fixture("w5-launch").folder), path: "/synthetic/replacement" } : null;
      const located = { chosen: outcome === "cancel" ? null : "/synthetic/chosen", found };
      await controlled(stopped, "w15a", name => {
        if (name === "game_launch") throw failure;
        return located;
      }, async ({ controller, calls, routes }) => {
        await controller.play();
        equal(controller.snapshot().error, failure);
        await controller.action("chooseFolder", failure);
        equal(calls.map(call => call.name), ["game_launch", "install_locate"]);
        if (outcome === "found") {
          equal(store.state.folder, found);
          equal(routes.map(route => route.id), ["w5"]);
        } else {
          equal(routes, []);
          equal(controller.snapshot().error, failure);
          equal(controller.snapshot().located, outcome === "empty" ? located : null);
          equal(store.state.ui.locate, null);
        }
      });
    }
  });

  await test("stopped.an_empty_folder_choice_is_answered_on_the_page", async () => {
    const failure = { code: "game.missing", rule: "gameMissing", args: { executable: "/synthetic/game" },
      actions: ["chooseFolder", "copyDetails"], detail: "the synthetic game was removed" };
    const chosen = "/synthetic/<empty> folder";
    await mounted(stopped, "w15a", name => {
      if (name === "game_launch") throw failure;
      if (name === "install_locate") return { chosen, found: null };
      throw new Error(`Unexpected ${name}`);
    }, async ({ calls, routes }) => {
      const control = id => root().querySelector(`[data-focus="${id}"]`);
      control("w15a-play").click();
      await settled();
      control("w15a-control-error-chooseFolder").click();
      await settled();
      equal(calls.map(call => call.name), ["game_launch", "install_locate"]);
      equal(routes, []);
      assert(root().textContent.includes(words("common.locate.none", { folder: dom.A.path(chosen) })),
        "The empty folder choice was not answered on the game's report");
      assert(control("w15a-control-error-chooseFolder"), "The refusal left with its folder choice");
      equal(store.state.ui.locate, null);
      equal(window.gdlCheck.audit().wordsWithoutFloor, []);
      control("w15a-install-there").click();
      await settled();
      equal(calls.length, 2);
      equal([store.state.install.folder, store.state.install.status, store.state.install.plan], [chosen, null, null]);
      equal(routes.map(route => route.id), ["w2"]);
    });
  });

  await test("stopped.copy_details_names_the_game_folder_and_last_exit_error", async () => {
    const container = dom.el("div");
    try {
      await controlled(stopped, "w15a", () => null, async ({ controller, calls, view }) => {
        root().append(container);
        await controller.action("copyDetails", view.game.exit.error, container);
        equal(calls, [{ name: "diagnostics_copy", args: { folder: view.game.folder, lastError: view.game.exit.error } }]);
      });
    } finally { container.remove(); }
  });
  await window.gdlCheck.show(fixture("w1"));
});

window.gdlPageTestGroups.push(async ({ test, equal, assert, dom, taskTurn }) => {
  const [store, router, ipc, cards, adding, marks] = await Promise.all([
    import(new URL("js/store.js", location.href)),
    import(new URL("js/router.js", location.href)),
    import(new URL("js/ipc.js", location.href)),
    import(new URL("js/pages/w6.js", location.href)),
    import(new URL("js/pages/w7.js", location.href)),
    import(new URL("js/components/marks.js", location.href)),
  ]);
  const states = await ipc.call("selfcheck_states");
  const copy = value => JSON.parse(JSON.stringify(value));
  const fixture = id => copy(states.find(view => view.id === id));
  const root = () => document.getElementById("gdl-root");
  const settled = taskTurn;
  const words = (key, args = {}) => dom.say(dom.el("span"), key, args).textContent;
  const buttonName = node => node.getAttribute("aria-label") ?? node.querySelector(".gdl-label")?.textContent ?? node.textContent;
  const named = (key, host = root()) => [...host.querySelectorAll("button")].find(node => buttonName(node) === words(key));
  const cardNodes = () => [...root().querySelectorAll(".gdl-card")];
  const cardWords = card => card.textContent;
  const visible = node => {
    for (let ancestor = node; ancestor; ancestor = ancestor.parentElement) if (ancestor.hidden) return false;
    return true;
  };

  /** A channel and every command reply remain synthetic, including accepted jobs. */
  function recording(answer, view) {
    const calls = [];
    const channels = [];
    const bridge = {
      call: async (name, args) => { calls.push({ name, args }); return answer(name, args, view); },
      channel: receive => { channels.push(receive); return { receive }; },
    };
    return { bridge, calls, channels };
  }

  /** The router keeps its preview controller apart from the controller under test. */
  async function controlled(module, supplied, answer, task, options = {}) {
    const view = typeof supplied === "string" ? fixture(supplied) : copy(supplied);
    await window.gdlCheck.show(view);
    router.go("w1");
    const record = recording(answer, view);
    const routes = [];
    const alerts = [];
    const controller = module.createController({ bridge: record.bridge, checking: false,
      navigate: (id, params) => routes.push({ id, params }), alert: (...args) => alerts.push(args), ...options });
    try { await task({ ...record, controller, routes, alerts, view }); }
    finally { controller.dispose(); await window.gdlCheck.show(fixture("w1")); }
  }

  /** Rendered actions send their arguments through a recording bridge, never native IPC. */
  async function mounted(module, supplied, answer, task) {
    const view = typeof supplied === "string" ? fixture(supplied) : copy(supplied);
    await window.gdlCheck.show(view);
    router.go("w1");
    const record = recording(answer, view);
    const routes = [];
    const unregister = router.register("expansion-actions-test", { ...module,
      render: context => ({ ...module.render({ ...context, checking: true, bridge: record.bridge,
        navigate: (id, params) => routes.push({ id, params }) }), id: "expansion-actions-test" }) });
    try {
      router.go("expansion-actions-test");
      await settled();
      await task({ ...record, routes, view });
    } finally {
      router.go("w1");
      unregister();
      await window.gdlCheck.show(fixture("w1"));
    }
  }

  await test("expansions.every_supplied_state_has_named_floored_words_without_native_work", async () => {
    const before = ipc.calls().length;
    const views = states.filter(view => ["W6", "W7"].includes(view.page));
    assert(views.some(view => view.page === "W6") && views.some(view => view.page === "W7"), "Expansion states are absent");
    for (const view of views) {
      await window.gdlCheck.show(view);
      equal(ipc.calls().length, before);
      equal(root().querySelectorAll("h1").length, 1);
      assert(root().querySelectorAll(".is-sel").length <= 1, `${view.id} selected more than one action`);
      equal(window.gdlCheck.missingStrings(), []);
      const audit = window.gdlCheck.audit();
      equal(audit.wordsWithoutFloor, []);
      equal(audit.scrollingFloors, []);
      equal(audit.stackedFloors, []);
      equal(audit.references, []);
      equal(audit.unnamedItems, []);
    }
  });

  await test("expansions.cards_keep_native_action_order_and_leave_is_only_a_line", async () => {
    for (const view of states.filter(value => value.page === "W6" && !value.confirm)) {
      await window.gdlCheck.show(view);
      const sections = cardNodes();
      equal(sections.length, 2);
      for (const [index, card] of view.cards.entries()) {
        const section = sections[index];
        const heading = section.querySelector("h2");
        assert(section.matches("section.gdl-floor"), "A card lost its named section or floor");
        equal(section.getAttribute("aria-labelledby"), heading.id);
        assert(heading.textContent.includes(words(`value.expansion.${card.expansion}`)), "The expansions changed order");
        const labels = [...section.querySelectorAll("button")].map(buttonName)
          .filter(label => label !== words("common.details"));
        equal(labels, card.actions.filter(action => action !== "leave").map(action => words(`card.action.${action}`)));
        equal(Boolean(named("card.action.leave", section)), false);
        equal(cardWords(section).includes(words("card.action.leave")), card.actions.includes("leave"));
      }
    }
  });

  await test("expansions.state_and_reason_never_invent_an_action", async () => {
    const view = fixture("w6-on");
    for (const card of view.cards) card.actions = [];
    await window.gdlCheck.show(view);
    for (const section of cardNodes()) equal(section.querySelectorAll("button").length, 0);
  });

  await test("expansions.a_native_reason_takes_the_place_of_the_general_state_line", async () => {
    for (const view of states.filter(value => value.page === "W6" && !value.confirm)) {
      await window.gdlCheck.show(view);
      for (const [index, card] of view.cards.entries()) {
        const text = cardWords(cardNodes()[index]);
        assert(text.includes(words(`card.state.${card.state}.stamp`)), `${view.id} lost the state stamp`);
        const key = card.reason ? `card.reason.${card.reason}` : `card.state.${card.state}.line`;
        assert(text.includes(words(key)), `${view.id} lost its native reason`);
        if (card.reason && words(key) !== words(`card.state.${card.state}.line`)) {
          assert(!text.includes(words(`card.state.${card.state}.line`)), `${view.id} duplicated a different general explanation`);
        }
      }
    }
  });

  await test("expansions.state_marks_are_decorative_and_match_their_meaning", async () => {
    for (const state of ["absent", "installing", "on", "off", "damaged", "outdated", "shadowed", "foreign", "conflict", "newer", "unavailable"]) {
      await window.gdlCheck.show(fixture(`w6-${state}`));
      const shown = cardNodes()[0].querySelector("svg.gdl-mark");
      const kind = state === "on" ? "tick" : ["off", "absent"].includes(state) ? "ring"
        : ["newer", "unavailable"].includes(state) ? "cross" : "wedge";
      equal([...shown.querySelectorAll("path")].map(node => node.getAttribute("d")),
        [...marks.mark(kind).querySelectorAll("path")].map(node => node.getAttribute("d")));
      equal(shown.getAttribute("aria-hidden"), "true");
    }
  });

  await test("expansions.receipt_facts_are_supplied_values_and_omit_unknown_sizes", async () => {
    const view = fixture("w6-on");
    view.cards[0].receipt.sourceName = "<b>synthetic & name.z64</b>";
    view.cards[1].receipt.sourceName = null;
    view.cards[1].receipt.intact = false;
    view.cards[1].receipt.remembersDump = false;
    await window.gdlCheck.show(view);
    for (const [index, card] of view.cards.entries()) {
      const section = cardNodes()[index];
      const receipt = card.receipt;
      assert(cardWords(section).includes(words("card.added", { date: dom.A.date(receipt.installed) })), "The installed date changed");
      assert(cardWords(section).includes(words("card.checked", { date: dom.A.date(receipt.checked) })), "The check date changed");
      assert(cardWords(section).includes(words(receipt.intact ? "card.intact" : "card.damagedThen")), "The check's intact finding changed");
      equal(cardWords(section).includes(words("card.remembers")), receipt.remembersDump);
      assert(cardWords(section).includes(words("card.verified", { verified: dom.A.value("verified", receipt.verified) })), "Verification was guessed");
      assert(!cardWords(section).includes(words("card.size", { size: dom.A.bytes(0, view.session.launcher.platform) })), "An unmeasured tree was called empty");
    }
    assert(cardWords(cardNodes()[0]).includes(view.cards[0].receipt.sourceName), "The source name lost literal characters");
    equal(cardNodes()[0].querySelector("b"), null);
  });

  await test("expansions.conflicts_show_both_native_sizes_without_turning_unknown_into_zero", async () => {
    const view = fixture("w6-conflict");
    await window.gdlCheck.show(view);
    const sizes = view.cards[0].sizes;
    assert(cardWords(cardNodes()[0]).includes(words("card.sizes", {
      on: dom.A.bytes(sizes.on.bytes, view.session.launcher.platform),
      off: dom.A.bytes(sizes.off.bytes, view.session.launcher.platform),
    })), "The conflict did not compare both sizes");
    view.cards[0].sizes.off = null;
    await window.gdlCheck.show(view);
    assert(cardWords(cardNodes()[0]).includes(words("card.size", {
      size: dom.A.bytes(sizes.on.bytes, view.session.launcher.platform),
    })), "The measured tree lost its size when the other measurement failed");
    assert(!cardWords(cardNodes()[0]).includes(words("card.size", { size: dom.A.bytes(0, view.session.launcher.platform) })),
      "An unmeasured tree was called empty");
  });

  await test("expansions.other_copies_and_unmanaged_names_stay_visible", async () => {
    const view = fixture("w6-shadowed");
    view.cards[0].unknownNames = ["notes.txt", "<private>.txt"];
    view.cards[0].variants = ["Extracted", "EXTRACTED.off"];
    view.cards[0].cleanupPending = true;
    await window.gdlCheck.show(view);
    const text = cardWords(cardNodes()[0]);
    assert(text.includes(words("card.used", { place: dom.A.value("place", view.cards[0].used.place) })), "The other copy's place is absent");
    assert(text.includes(words("card.unknown", { names: dom.A.list(view.cards[0].unknownNames) })), "Unmanaged names are absent");
    assert(text.includes(words("card.variants", { names: dom.A.list(view.cards[0].variants) })), "Case variants are absent");
    assert(text.includes(words("card.cleanupPending")), "Pending cleanup is absent");
  });

  await test("expansions.every_confirmation_selects_and_focuses_its_safe_choice", async () => {
    for (const [id, safe] of [["w6-confirm-remove", "dialog.remove.keep"], ["w6-confirm-keep", "dialog.keep.back"],
      ["w6-confirm-forget", "dialog.forget.back"], ["w7-replace", "dialog.replace.back"],
      ["w7-remove-then-add", "dialog.removeThenAdd.back"]]) {
      await window.gdlCheck.show(fixture(id));
      const modal = root().querySelector("dialog[open]");
      assert(modal, `${id} did not open its confirmation`);
      const choice = named(safe, modal);
      assert(modal.querySelector("button") === choice, `${id} put the destructive choice first`);
      assert(choice.classList.contains("is-sel"), `${id} selected the destructive choice`);
      assert(document.activeElement === choice, `${id} did not focus its safe choice`);
      modal.dispatchEvent(new Event("cancel", { cancelable: true }));
      await settled();
      equal(root().querySelector("dialog[open]"), null);
    }
  });

  await test("expansions.keep_names_the_discarded_size_or_leaves_it_unknown", async () => {
    const view = fixture("w6-confirm-keep");
    await window.gdlCheck.show(view);
    assert(root().querySelector("dialog[open]").textContent.includes(words("dialog.keep.body", {
      size: dom.A.bytes(view.changePlan.size.bytes, view.session.launcher.platform),
    })), "Keep did not describe the discarded tree's measured size");
    view.changePlan.size = null;
    await window.gdlCheck.show(view);
    assert(root().querySelector("dialog[open]").textContent.includes(words("dialog.keep.bodyNoSize")),
      "Keep guessed a size after measurement failed");
  });

  await test("add_expansion.waiting_go_stays_focusable_with_its_reason", async () => {
    for (const id of ["w7-empty", "w7-refused", "w7-short", "w7-remove-first"]) {
      const view = fixture(id);
      await window.gdlCheck.show(view);
      const go = named(`page.w7.go.${view.ui.expansion.change}`);
      assert(go && !go.disabled, `${id} removed Go from keyboard access`);
      equal(go.getAttribute("aria-disabled"), "true");
      const reason = document.getElementById(go.getAttribute("aria-describedby"));
      assert(reason && reason.textContent.trim(), `${id} has no waiting reason`);
    }
    await window.gdlCheck.show(fixture("w7-fits"));
    assert(named("page.w7.go.add").getAttribute("aria-disabled") !== "true", "A fitted plan still waits");
  });

  await test("add_expansion.remove_first_has_one_selected_removal_action", async () => {
    const view = fixture("w7-remove-first");
    await window.gdlCheck.show(view);
    const removal = named("action.removeThenAdd");
    assert(removal?.classList.contains("is-sel"), "Removal did not receive primary selection");
    assert(!named("page.w7.go.repair").classList.contains("is-sel"), "The blocked repair remained selected too");
    assert(root().textContent.includes(words("error.expansion.spaceForRepair.body", {
      needed: dom.A.bytes(view.expansionPlan.neededBytes, view.session.launcher.platform),
      available: dom.A.bytes(view.expansionPlan.availableBytes, view.session.launcher.platform),
      freed: dom.A.bytes(view.expansionPlan.oldBytes, view.session.launcher.platform),
    })), "The removal-first explanation lost its native byte values");
  });

  await test("add_expansion.a_short_plan_has_no_removal_offer", async () => {
    await window.gdlCheck.show(fixture("w7-short"));
    assert(root().textContent.includes(words("error.space.insufficient.title")), "The space refusal is absent");
    equal(named("action.removeThenAdd"), undefined);
  });

  await test("add_expansion.the_recognised_title_is_literal_and_only_the_file_count_is_shown", async () => {
    const view = fixture("w7-fits");
    view.source.title = "<b>Synthetic & cartridge</b>";
    await window.gdlCheck.show(view);
    assert(root().textContent.includes(view.source.title), "The native title was changed");
    equal(root().querySelector("main b"), null);
    assert(root().textContent.includes(words("common.recognised")), "The native recognition is absent");
    assert(root().textContent.includes(words("page.w7.files", { n: dom.A.count(view.source.files.length) })), "The file count changed");
    equal([...root().querySelectorAll(".gdl-tech")].filter(node => node.textContent === view.source.files.join("\n")), []);
    equal([...root().querySelectorAll(".gdl-w7-acts > *")].map(node => node.id || node.dataset.focus), ["w7-space", "w7-go"]);
  });

  await test("add_expansion.a_refused_dump_keeps_the_native_reason_without_a_which_link", async () => {
    const view = fixture("w7-refused");
    view.confirm = "which";
    await window.gdlCheck.show(view);
    await settled();
    assert(document.getElementById("w7-source-refused")?.textContent.includes(words(`error.${view.source.problem.code}.title`)),
      "The refusal does not name what is wrong");
    assert(root().textContent.includes(words(`error.${view.source.problem.code}.body`)), "The native source refusal was replaced");
    assert(named("page.w7.chooseAnother"), "A refused dump has no replacement chooser");
    equal(root().querySelector('[data-focus="which-files"], .gdl-source-choices .gdl-link'), null);
    equal(document.querySelector("dialog[open]"), null);
  });

  await test("add_expansion.drag_feedback_uses_the_native_event_and_clears_on_leave", async () => {
    await window.gdlCheck.show(fixture("w7-empty"));
    store.event("tauri://drag-enter", { position: { x: 10, y: 20 } });
    await settled();
    assert(root().textContent.includes(words("page.w7.dragOver")), "The drag did not show release feedback");
    store.event("tauri://drag-leave", {});
    await settled();
    assert(!root().textContent.includes(words("page.w7.dragOver")), "Drag feedback survived leaving the page");
  });

  await test("add_expansion.pickers_identify_the_selected_slot_and_plan_only_the_native_source_path", async () => {
    for (const expansion of ["n64", "dreamcast"]) {
      const view = fixture(expansion === "n64" ? "w7-fits" : "w7-replace");
      view.confirm = null;
      await controlled(adding, view, name => name === "pick_source" ? view.source : view.expansionPlan,
        async ({ controller, calls }) => {
          await controller.chooseSource();
          equal(calls, [
            { name: "pick_source", args: { slot: expansion } },
            { name: "plan_expansion", args: { folder: view.folder.path, platform: expansion, source: view.source.path } },
          ]);
          equal(store.state.expansion.plan, view.expansionPlan);
        });
    }
  });

  await test("add_expansion.cancelling_the_picker_keeps_the_previous_dump_and_plan", async () => {
    await controlled(adding, "w7-fits", () => null, async ({ controller, calls }) => {
      const before = copy(store.state.expansion);
      await controller.chooseSource();
      equal(store.state.expansion.source, before.source);
      equal(store.state.expansion.plan, before.plan);
      equal(store.state.expansion.sourceReading, false);
      equal(calls.map(call => call.name), ["pick_source"]);
    });
  });

  await test("add_expansion.a_pending_picker_cannot_be_opened_twice", async () => {
    let finish;
    await controlled(adding, "w7-empty", () => new Promise(resolve => { finish = resolve; }),
      async ({ controller, calls }) => {
        const pending = controller.chooseSource();
        await controller.chooseSource();
        equal(calls.length, 1);
        equal(store.state.expansion.sourceReading, true);
        finish(null);
        await pending;
        equal(store.state.expansion.sourceReading, false);
      });
  });

  await test("add_expansion.only_the_latest_identified_dump_can_make_a_plan", async () => {
    const resolvers = new Map();
    const source = fixture("w7-fits").source;
    const plan = fixture("w7-fits").expansionPlan;
    await controlled(adding, "w7-empty", (name, args) => name === "source_identify"
      ? new Promise(resolve => resolvers.set(args.path, resolve)) : plan,
    async ({ controller, calls }) => {
      const first = controller.source("/synthetic/first.z64");
      const second = controller.source("/synthetic/second.z64");
      resolvers.get("/synthetic/second.z64")({ ...source, path: "/synthetic/second.z64" });
      await second;
      resolvers.get("/synthetic/first.z64")({ ...source, path: "/synthetic/first.z64" });
      await first;
      equal(store.state.expansion.source.path, "/synthetic/second.z64");
      equal(calls.filter(call => call.name === "plan_expansion").map(call => call.args.source), ["/synthetic/second.z64"]);
    });
  });

  await test("add_expansion.a_late_plan_cannot_replace_the_newer_dumps_plan", async () => {
    const resolvers = new Map();
    const view = fixture("w7-fits");
    await controlled(adding, "w7-empty", (name, args) => name === "source_identify"
      ? { ...view.source, path: args.path } : new Promise(resolve => resolvers.set(args.source, resolve)),
    async ({ controller }) => {
      const first = controller.source("/synthetic/first.z64");
      await settled();
      const second = controller.source("/synthetic/second.z64");
      await settled();
      resolvers.get("/synthetic/second.z64")({ ...view.expansionPlan, planId: "p-second" });
      await second;
      resolvers.get("/synthetic/first.z64")({ ...view.expansionPlan, planId: "p-first" });
      await first;
      equal(store.state.expansion.plan.planId, "p-second");
    });
  });

  await test("add_expansion.leaving_or_changing_folder_discards_a_source_reply", async () => {
    for (const leave of ["dispose", "folder"]) {
      let finish;
      await controlled(adding, "w7-empty", () => new Promise(resolve => { finish = resolve; }),
        async ({ controller, calls }) => {
          const pending = controller.source("/synthetic/source.z64");
          if (leave === "dispose") controller.dispose();
          else store.set({ folder: { ...store.state.folder, path: "/synthetic/other-game" } });
          finish(fixture("w7-fits").source);
          await pending;
          equal(store.state.expansion.source, null);
          equal(calls.map(call => call.name), ["source_identify"]);
        });
    }
  });

  await test("add_expansion.refused_unchecked_and_other_slot_reports_cannot_be_planned", async () => {
    for (const source of [fixture("w7-refused").source,
      { ...fixture("w7-fits").source, verdict: "unchecked" },
      { ...fixture("w7-fits").source, slot: "dreamcast" }]) {
      await controlled(adding, "w7-empty", () => source, async ({ controller, calls }) => {
        await controller.source(source.path);
        await controller.start();
        equal(calls.map(call => call.name), ["source_identify"]);
        equal(store.state.expansion.plan, null);
      });
    }
  });

  await test("add_expansion.hidden_or_read_only_expansions_never_choose_plan_or_start", async () => {
    for (const refusal of ["switch", "folder"]) {
      const view = fixture("w7-fits");
      if (refusal === "switch") view.session.expansionsShown = false;
      else view.folder.canChange = false;
      await controlled(adding, view, () => { throw new Error("No command is permitted"); },
        async ({ controller, calls }) => {
          await controller.chooseSource();
          await controller.source("/synthetic/source.z64");
          await controller.plan();
          await controller.start();
          controller.removeThenAdd();
          await controller.confirm();
          equal(calls, []);
        });
    }
  });

  await test("add_expansion.empty_short_and_remove_first_plans_cannot_start_the_install", async () => {
    for (const id of ["w7-empty", "w7-refused", "w7-short", "w7-remove-first"]) {
      await controlled(adding, id, () => null, async ({ controller, calls, routes }) => {
        await controller.start();
        equal(calls, []);
        equal(routes, []);
      });
    }
  });

  await test("add_expansion.start_buffers_events_until_the_reply_and_refuses_a_second_click", async () => {
    let finish;
    const view = fixture("w7-fits");
    await controlled(adding, view, (name, args) => {
      args.events.receive({ kind: "started", jobId: "j-expansion", job: "expansionInstall", progress: "phase", phases: view.expansionPlan.phases });
      args.events.receive({ kind: "phase", id: "unpack", unit: "bytes", cancellable: true });
      return new Promise(resolve => { finish = resolve; });
    }, async ({ controller, calls, routes }) => {
      const pending = controller.start();
      await controller.start();
      equal(calls.length, 1);
      equal(store.state.expansion.starting, true);
      finish({ jobId: "j-expansion" });
      await pending;
      equal(calls[0].name, "job_start");
      equal(calls[0].args.planId, view.expansionPlan.planId);
      equal(store.state.job.kind, "expansionInstall");
      equal(store.state.job.from, "w7");
      equal(store.state.job.folder, view.folder.path);
      equal(store.state.job.phase.id, "unpack");
      equal(routes.map(route => route.id), ["w3"]);
    });
  });

  await test("add_expansion.an_accepted_job_keeps_its_channel_after_the_page_is_left", async () => {
    let finish;
    await controlled(adding, "w7-fits", () => new Promise(resolve => { finish = resolve; }),
      async ({ controller, channels, routes }) => {
        const pending = controller.start();
        controller.dispose();
        finish({ jobId: "j-accepted" });
        await pending;
        channels[0]({ kind: "phase", id: "publish", unit: "none", cancellable: false });
        equal(store.state.job.jobId, "j-accepted");
        equal(store.state.job.phase.id, "publish");
        equal(routes.map(route => route.id), ["w3"]);
      });
  });

  await test("add_expansion.start_refusal_stays_on_its_page_and_invalidates_the_consumed_plan", async () => {
    const failure = { code: "internal", rule: "planUnknown", args: {}, actions: ["retry", "copyDetails"], detail: "Synthetic expired plan" };
    await controlled(adding, "w7-fits", () => { throw failure; }, async ({ controller, routes, alerts }) => {
      await controller.start();
      equal(store.state.expansion.error, failure);
      equal(store.state.expansion.plan, null);
      equal(store.state.expansion.starting, false);
      equal(routes, []);
      equal(alerts.length, 1);
    });
  });

  await test("add_expansion.replace_waits_for_confirmation_and_cancel_starts_nothing", async () => {
    const view = fixture("w7-replace");
    view.confirm = null;
    await controlled(adding, view, () => ({ jobId: "j-replace" }), async ({ controller, calls, routes }) => {
      await controller.start();
      equal(store.state.confirm, "replace");
      equal(calls, []);
      controller.cancel();
      await controller.confirm();
      equal(calls, []);
      await controller.start();
      await controller.confirm();
      equal(calls.map(call => call.name), ["job_start"]);
      equal(routes.map(route => route.id), ["w3"]);
    });
  });

  await test("add_expansion.replace_consent_does_not_transfer_to_a_new_dump_or_plan", async () => {
    for (const changed of ["source", "plan"]) {
      const view = fixture("w7-replace");
      view.confirm = null;
      await controlled(adding, view, () => null, async ({ controller, calls }) => {
        await controller.start();
        const input = store.state.expansion;
        store.set({ expansion: { ...input, [changed]: copy(input[changed]) } });
        await controller.confirm();
        equal(store.state.confirm, null);
        equal(calls, []);
      });
    }
  });

  await test("add_expansion.removal_first_is_planned_only_after_consent_and_keeps_the_same_dump", async () => {
    const removal = fixture("w6-confirm-remove").changePlan;
    await controlled(adding, "w7-remove-first", name => name === "plan_expansion_change" ? removal : { jobId: "j-removal" },
      async ({ controller, calls, routes, view }) => {
        controller.removeThenAdd();
        equal(store.state.confirm, "removeThenAdd");
        equal(calls, []);
        await controller.confirm();
        equal(calls[0], { name: "plan_expansion_change", args: { folder: view.folder.path, platform: "n64", request: { kind: "remove" } } });
        equal(calls[1].name, "job_start");
        equal(calls[1].args.planId, removal.planId);
        equal(store.state.job.kind, "expansionRemove");
        equal(store.state.expansion.continuation, { folder: view.folder.path, source: view.source, expansion: "n64", jobId: "j-removal" });
        equal(routes.map(route => route.id), ["w3"]);
        equal(calls.filter(call => call.name === "plan_expansion"), []);
      });
  });

  await test("add_expansion.a_refused_removal_never_plans_or_starts_an_add", async () => {
    const failure = { code: "expansion.playerFilesInside", rule: "dumpInside", args: { path: "/synthetic/dump.z64" },
      actions: ["chooseSource", "copyDetails"], detail: "Synthetic protected dump" };
    await controlled(adding, "w7-remove-first", () => { throw failure; }, async ({ controller, calls, routes }) => {
      controller.removeThenAdd();
      await controller.confirm();
      equal(calls.map(call => call.name), ["plan_expansion_change"]);
      equal(store.state.expansion.error, failure);
      equal(routes, []);
      equal(store.state.expansion.continuation ?? null, null);
    });
  });

  await test("add_expansion.returning_after_removal_replans_add_but_does_not_start_it", async () => {
    const view = fixture("w7-remove-first");
    await controlled(adding, view, () => fixture("w7-fits").expansionPlan,
      async ({ controller, calls, routes }) => {
        controller.mount({ removed: true });
        await settled();
        equal(store.state.expansion.change, "add");
        equal(calls, [{ name: "plan_expansion", args: { folder: view.folder.path, platform: "n64", source: view.source.path } }]);
        equal(routes, []);
      });
  });

  await test("add_expansion.forwarded_paths_consume_only_the_first_without_joining_it", async () => {
    const source = fixture("w7-fits").source;
    await controlled(adding, "w7-empty", (name, args) => name === "source_identify" ? { ...source, path: args.path }
      : fixture("w7-fits").expansionPlan, async ({ controller, calls }) => {
      store.event("open-paths", { paths: ["/synthetic/first.z64", "/synthetic/second.z64"] });
      controller.mount();
      await settled();
      equal(calls.filter(call => call.name === "source_identify"), [{ name: "source_identify", args: { path: "/synthetic/first.z64", slot: "n64" } }]);
      equal(store.state.session.paths, []);
    });
  });

  await test("add_expansion.a_planning_wrong_slot_reidentifies_the_same_path_for_the_found_expansion", async () => {
    for (const [before, after] of [["w7-fits", "w7-replace"], ["w7-replace", "w7-fits"]]) {
      const view = fixture(before);
      view.confirm = null;
      const next = fixture(after);
      const found = next.ui.expansion.expansion;
      const failure = { code: "source.wrongSlot", rule: "wrongSlot", args: { wanted: view.source.slot, found },
        actions: ["useInOtherSlot", "chooseSource"], detail: "The synthetic source changed consoles" };
      const source = { ...next.source, path: view.source.path };
      const plan = { ...next.expansionPlan, change: "add", planId: "p-other-slot" };
      let refused = false;
      await controlled(adding, view, (name, args) => {
        if (name === "source_identify") return source;
        if (name === "plan_expansion" && !refused) { refused = true; throw failure; }
        if (name === "plan_expansion") return plan;
        throw new Error(`Unexpected command ${name}`);
      }, async ({ controller, calls }) => {
        await controller.plan();
        equal(store.state.expansion.error, failure);
        store.set({ confirm: "replace" });
        await controller.action("useInOtherSlot", store.state.expansion.error);
        equal(store.state.confirm, null);
        equal(store.state.expansion.expansion, found);
        equal(store.state.expansion.change, "add");
        equal(store.state.expansion.source, source);
        equal(store.state.expansion.plan, plan);
        equal(store.state.expansion.error, null);
        equal(calls, [
          { name: "plan_expansion", args: { folder: view.folder.path, platform: view.source.slot, source: view.source.path } },
          { name: "source_identify", args: { path: view.source.path, slot: found } },
          { name: "plan_expansion", args: { folder: view.folder.path, platform: found, source: view.source.path } },
        ]);
      });
    }
  });

  await test("add_expansion.a_finished_wrong_slot_refusal_switches_without_reusing_the_old_plan", async () => {
    const view = fixture("w7-fits");
    const found = fixture("w7-replace");
    const failure = { code: "source.wrongSlot", rule: "wrongSlot", args: { wanted: "n64", found: "dreamcast" },
      actions: ["useInOtherSlot", "chooseSource"], detail: "The synthetic job found another console" };
    let finish;
    await controlled(adding, view, name => name === "source_identify" ? new Promise(resolve => { finish = resolve; })
      : { ...found.expansionPlan, change: "add" }, async ({ controller, calls }) => {
      store.set({ confirm: "replace", job: { jobId: "j-wrong-slot", from: "w7", folder: view.folder.path,
        kind: "expansionInstall", finished: { outcome: "failed", error: failure, changes: "none", result: null } } });
      const displayed = { ...copy(failure), changes: "none" };
      assert(displayed !== failure, "The task's displayed refusal must be a distinct object");
      controller.mount({ action: "useInOtherSlot", error: displayed });
      await settled();
      equal(store.state.expansion.expansion, "dreamcast");
      equal(store.state.expansion.plan, null);
      equal(store.state.expansion.source, null);
      equal(store.state.confirm, null);
      await controller.confirm();
      equal(calls, [{ name: "source_identify", args: { path: view.source.path, slot: "dreamcast" } }]);
      finish({ ...found.source, path: view.source.path });
      await settled();
      equal(calls.map(call => call.name), ["source_identify", "plan_expansion"]);
      equal(store.state.expansion.plan.expansion, "dreamcast");
    });
  });

  await test("add_expansion.other_slot_choices_refuse_gamecube_unknown_and_hidden_expansions", async () => {
    for (const found of ["gamecube", "unknown", null, "n64", "dreamcast"]) {
      const failure = { code: "source.wrongSlot", rule: "wrongSlot", args: { wanted: "n64", found },
        actions: ["useInOtherSlot", "chooseSource"], detail: "Synthetic unsuitable slot" };
      const view = fixture("w7-fits");
      if (found === "dreamcast") view.session.expansionsShown = false;
      await controlled(adding, view, () => { throw new Error("The refused slot invoked native code"); },
        async ({ controller, calls }) => {
          store.set({ expansion: { ...store.state.expansion, error: failure } });
          await controller.action("useInOtherSlot", failure);
          equal(calls, []);
          equal(store.state.expansion.expansion, "n64");
        });
      await mounted(adding, view, () => null, async () => {
        store.set({ expansion: { ...store.state.expansion, error: failure } });
        await settled();
        equal(named("action.useInOtherSlot"), undefined);
      });
    }
  });

  await test("add_expansion.a_stale_wrong_slot_action_cannot_redirect_a_new_source", async () => {
    const view = fixture("w7-fits");
    const failure = { code: "source.wrongSlot", rule: "wrongSlot", args: { wanted: "n64", found: "dreamcast" },
      actions: ["useInOtherSlot", "chooseSource"], detail: "Synthetic earlier refusal" };
    await controlled(adding, view, () => null, async ({ controller, calls }) => {
      store.set({ expansion: { ...store.state.expansion, error: failure } });
      store.set({ expansion: { ...store.state.expansion, error: null,
        source: { ...view.source, path: "/synthetic/later.z64" } } });
      await controller.action("useInOtherSlot", failure);
      equal(calls, []);
      equal(store.state.expansion.expansion, "n64");
      equal(store.state.expansion.source.path, "/synthetic/later.z64");
    });
  });

  await test("add_expansion.the_other_slot_continuation_identifies_again_as_an_add", async () => {
    const view = fixture("w7-replace");
    await controlled(adding, "w7-empty", name => name === "source_identify" ? view.source : view.expansionPlan,
      async ({ controller, calls }) => {
        controller.mount({ slot: "dreamcast", path: view.source.path });
        await settled();
        equal(store.state.expansion.expansion, "dreamcast");
        equal(store.state.expansion.change, "add");
        equal(calls[0], { name: "source_identify", args: { path: view.source.path, slot: "dreamcast" } });
      });
  });

  await test("add_expansion.refresh_keeps_its_label_while_the_native_plan_is_a_repair", async () => {
    const view = fixture("w7-fits");
    view.ui.expansion.change = "refresh";
    view.expansionPlan.change = "repair";
    await window.gdlCheck.show(view);
    assert(root().querySelector("h1").textContent.includes(words("page.w7.title.refresh", { expansion: dom.A.value("expansion", "n64") })),
      "Refresh lost the action the player selected");
    assert(named("page.w7.go.refresh"), "Refresh was labelled by the library's change variant");
  });

  await test("add_expansion.a_real_go_click_starts_the_supplied_plan", async () => {
    await mounted(adding, "w7-fits", () => ({ jobId: "j-click" }), async ({ calls, routes, view }) => {
      named("page.w7.go.add").click();
      await settled();
      equal(calls.map(call => call.name), ["job_start"]);
      equal(calls[0].args.planId, view.expansionPlan.planId);
      equal(routes.map(route => route.id), ["w3"]);
    });
  });

  // Each expansion page answers a chosen folder without an installation itself; Welcome no longer can.
  const emptyChoice = "/synthetic/<empty> folder";
  const folderRefusal = { code: "journal.unreadable", rule: "journal", args: {}, actions: ["chooseFolder", "copyDetails"],
    detail: "synthetic" };
  async function answeredOnThePage({ calls, routes }, first, choose, installThere) {
    const control = id => root().querySelector(`[data-focus="${id}"]`);
    control(choose).click();
    await settled();
    equal(calls.map(call => call.name), [first, "install_locate"]);
    equal(routes, []);
    assert(root().textContent.includes(words("common.locate.none", { folder: dom.A.path(emptyChoice) })),
      "The empty folder choice was not answered on its page");
    assert(control(choose), "The refusal left with its folder choice");
    equal(store.state.ui.locate, null);
    equal(window.gdlCheck.audit().wordsWithoutFloor, []);
    control(installThere).click();
    await settled();
    equal(calls.length, 2);
    equal([store.state.install.folder, store.state.install.status, store.state.install.plan], [emptyChoice, null, null]);
    equal(routes.map(route => route.id), ["w2"]);
  }

  await test("expansions.an_empty_folder_choice_is_answered_on_the_page", async () => {
    await mounted(cards, "w6-on", name => {
      if (name === "plan_expansion_change") throw folderRefusal;
      if (name === "install_locate") return { chosen: emptyChoice, found: null };
      throw new Error(`Unexpected ${name}`);
    }, async record => {
      named("card.action.check", cardNodes()[0]).click();
      await settled();
      await answeredOnThePage(record, "plan_expansion_change", "card-n64-error-chooseFolder", "w6-install-there");
    });
  });

  await test("add_expansion.an_empty_folder_choice_is_answered_on_the_page", async () => {
    await mounted(adding, "w7-fits", name => {
      if (name === "job_start") throw folderRefusal;
      if (name === "install_locate") return { chosen: emptyChoice, found: null };
      throw new Error(`Unexpected ${name}`);
    }, async record => {
      named("page.w7.go.add").click();
      await settled();
      await answeredOnThePage(record, "job_start", "w7-error-chooseFolder", "w7-install-there");
    });
  });

  await test("expansions.source_actions_open_the_selected_expansion_without_native_work", async () => {
    for (const [id, action] of [["w6-absent", "add"], ["w6-damaged", "repair"],
      ["w6-outdated", "refresh"], ["w6-foreign", "replace"]]) {
      await controlled(cards, id, () => null, async ({ controller, calls, routes }) => {
        await controller.cardAction("n64", action);
        equal(calls, []);
        equal(routes, [{ id: "w7", params: { expansion: "n64", change: action } }]);
        equal(store.state.expansion.expansion, "n64");
        equal(store.state.expansion.change, action);
        equal(store.state.expansion.source, null);
        equal(store.state.expansion.plan, null);
      });
    }
  });

  await test("expansions.unoffered_actions_and_leave_never_call_native_code", async () => {
    for (const [id, actions] of [["w6-foreign-not-folder", ["adopt", "replace", "remove", "leave"]],
      ["w6-damaged-receipt-unreadable", ["adopt", "check"]], ["w6-newer", ["keepOn", "keepOff", "remove"]]]) {
      await controlled(cards, id, () => null, async ({ controller, calls, routes }) => {
        for (const action of actions) await controller.cardAction("n64", action);
        equal(calls, []);
        equal(routes, []);
      });
    }
  });

  await test("expansions.switch_check_and_adopt_start_the_native_request_and_job_kind", async () => {
    const cases = [["w6-off", "on", { kind: "enable", enabled: true }, "expansionToggle"],
      ["w6-on", "off", { kind: "enable", enabled: false }, "expansionToggle"],
      ["w6-on", "check", { kind: "check", tree: null }, "verify"],
      ["w6-foreign", "adopt", { kind: "adopt" }, "expansionAdopt"]];
    for (const [id, action, request, kind] of cases) {
      const plan = { ...fixture("w6-confirm-remove").changePlan, request };
      await controlled(cards, id, name => name === "plan_expansion_change" ? plan : { jobId: `j-${action}` },
        async ({ controller, calls, routes, view }) => {
          await controller.cardAction("n64", action);
          equal(calls[0], { name: "plan_expansion_change", args: { folder: view.folder.path, platform: "n64", request } });
          equal(calls[1].name, "job_start");
          equal(calls[1].args.planId, plan.planId);
          equal(store.state.job.kind, kind);
          equal(store.state.job.from, "w6");
          equal(store.state.confirm, null);
          equal(routes.map(route => route.id), ["w3"]);
        });
    }
  });

  await test("expansions.remove_keep_and_forget_wait_for_consent_then_use_the_planned_request", async () => {
    for (const [id, action, request] of [["w6-confirm-remove", "remove", { kind: "remove" }],
      ["w6-confirm-keep", "keepOn", { kind: "keep", tree: "extracted" }],
      ["w6-confirm-keep", "keepOff", { kind: "keep", tree: "extracted.off" }],
      ["w6-confirm-forget", "forget", { kind: "forget" }]]) {
      const view = fixture(id);
      view.confirm = null;
      const plan = { ...view.changePlan, request, tree: request.tree ?? null };
      await controlled(cards, view, name => name === "plan_expansion_change" ? plan : { jobId: "j-confirmed" },
        async ({ controller, calls, routes }) => {
          await controller.cardAction("n64", action);
          equal(calls, [{ name: "plan_expansion_change", args: { folder: view.folder.path, platform: "n64", request } }]);
          equal(store.state.confirm, request.kind);
          equal(routes, []);
          await controller.confirm();
          equal(calls.map(call => call.name), ["plan_expansion_change", "job_start"]);
          equal(calls[1].args.planId, plan.planId);
          equal(routes.map(route => route.id), ["w3"]);
        });
    }
  });

  await test("expansions.cancel_retires_its_confirmation_and_noop_plans_need_none", async () => {
    for (const nothingToDo of [false, true]) {
      const plan = { ...fixture("w6-confirm-remove").changePlan, nothingToDo };
      await controlled(cards, "w6-on", name => name === "plan_expansion_change" ? plan : { jobId: "j-noop" },
        async ({ controller, calls, routes }) => {
          await controller.cardAction("n64", "remove");
          if (!nothingToDo) {
            controller.cancel();
            await controller.confirm(plan);
            equal(calls.map(call => call.name), ["plan_expansion_change"]);
            equal(routes, []);
          } else {
            equal(calls.map(call => call.name), ["plan_expansion_change", "job_start"]);
            equal(routes.map(route => route.id), ["w3"]);
          }
          equal(store.state.confirm, null);
        });
    }
  });

  await test("expansions.a_pending_plan_cannot_be_started_twice_or_accept_a_late_folder_reply", async () => {
    let finish;
    await controlled(cards, "w6-on", () => new Promise(resolve => { finish = resolve; }),
      async ({ controller, calls, routes }) => {
        const pending = controller.cardAction("n64", "remove");
        await controller.cardAction("n64", "remove");
        equal(calls.length, 1);
        store.set({ folder: { ...store.state.folder, path: "/synthetic/other-game" } });
        finish(fixture("w6-confirm-remove").changePlan);
        await pending;
        equal(store.state.expansion.plan, null);
        equal(store.state.confirm, null);
        equal(routes, []);
      });
  });

  await test("expansions.the_plan_reply_must_match_the_expansion_and_request", async () => {
    for (const mismatch of ["expansion", "request"]) {
      const plan = fixture("w6-confirm-remove").changePlan;
      if (mismatch === "expansion") plan.expansion = "dreamcast";
      else plan.request = { kind: "adopt" };
      await controlled(cards, "w6-on", () => plan, async ({ controller, calls, routes }) => {
        await controller.cardAction("n64", "remove");
        equal(calls.map(call => call.name), ["plan_expansion_change"]);
        equal(store.state.expansion.plan, null);
        equal(routes, []);
      });
    }
  });

  await test("expansions.a_refused_change_stays_on_the_originating_card", async () => {
    const failure = { code: "folder.collision", rule: "present", args: { path: "/synthetic/expansion.json" },
      actions: ["copyDetails"], detail: "Synthetic occupied receipt" };
    await controlled(cards, "w6-foreign", () => { throw failure; }, async ({ controller, routes, alerts }) => {
      await controller.cardAction("n64", "adopt");
      equal(controller.snapshot().error, failure);
      equal(controller.snapshot().errorExpansion, "n64");
      equal(controller.snapshot().pending, false);
      equal(routes, []);
      equal(alerts.length, 1);
    });
    await mounted(cards, "w6-foreign", () => { throw failure; }, async () => {
      named("card.action.adopt", cardNodes()[0]).click();
      await settled();
      assert(cardNodes()[0].querySelector(".gdl-error"), "The refusal is not on its card");
      equal(cardNodes()[1].querySelector(".gdl-error"), null);
      assert(root().querySelectorAll(".is-sel").length <= 1, "The refusal and card both selected an action");
    });
  });

  await test("expansions.channel_events_before_the_start_reply_keep_the_card_origin", async () => {
    const plan = { ...fixture("w6-confirm-remove").changePlan, request: { kind: "check", tree: null } };
    await controlled(cards, "w6-on", (name, args) => {
      if (name === "plan_expansion_change") return plan;
      args.events.receive({ kind: "started", jobId: "j-check", job: "verify", progress: "phase", phases: plan.phases });
      args.events.receive({ kind: "phase", id: "verify", unit: "bytes", cancellable: true });
      return { jobId: "j-check" };
    }, async ({ controller, routes }) => {
      await controller.cardAction("n64", "check");
      equal(store.state.job.from, "w6");
      equal(store.state.job.kind, "verify");
      equal(store.state.job.phase.id, "verify");
      equal(routes.map(route => route.id), ["w3"]);
    });
  });

  await test("expansions.open_task_attaches_to_running_work_and_otherwise_opens_recovery", async () => {
    for (const running of [false, true]) {
      await controlled(cards, "w6-installing", () => ({ attached: true }), async ({ controller, calls, routes }) => {
        if (running) store.set({ job: { jobId: "j-running", kind: "expansionInstall", finished: null } });
        await controller.cardAction("n64", "openTask");
        equal(routes.map(route => route.id), [running ? "w3" : "w13"]);
        equal(calls.map(call => call.name), running ? ["job_attach"] : []);
        if (running) equal(calls[0].args.jobId, "j-running");
      });
    }
  });

  await test("expansions.newer_launcher_actions_use_only_native_openers", async () => {
    await controlled(cards, "w6-newer", () => null, async ({ controller, calls, view, routes }) => {
      await controller.cardAction("n64", "updateLauncher");
      await controller.cardAction("n64", "openInstalledLauncher");
      equal(calls, [{ name: "open_link", args: { id: "releases" } },
        { name: "open_installed_launcher", args: { folder: view.folder.path } }]);
      equal(routes, []);
    });
  });

  await test("expansions.status_reads_discard_older_replies_and_keep_job_returned_cards", async () => {
    const pending = [];
    await controlled(cards, "w6-on", () => new Promise(resolve => pending.push(resolve)),
      async ({ controller, view }) => {
        const first = controller.read();
        const second = controller.read();
        const fresh = fixture("w6-off").cards;
        pending[1](fresh);
        await second;
        pending[0](view.cards);
        await first;
        equal(store.state.cards, fresh);
      });
    await controlled(cards, "w6-on", () => fixture("w6-absent").cards, async ({ controller, view }) => {
      const returned = { ...view.cards[0], cleanupPending: true };
      store.set({ result: { kind: "expansionInstalled", expansion: "n64", change: "add", card: returned,
        notices: [{ source: "expansion", rule: "cleanupLeft", code: "io.failed", args: {}, detail: "Synthetic leftover" }] } });
      await controller.read({ preserveResult: true });
      equal(store.state.cards.find(card => card.expansion === "n64"), returned);
      equal(store.state.result.notices.length, 1);
    });
  });

  await test("expansions.switching_installations_hides_old_cards_results_and_notices_until_the_new_status", async () => {
    const view = fixture("w6-on");
    const replacement = { ...view.folder, path: "/synthetic/replacement-game" };
    const next = fixture("w6-absent").cards;
    let finish;
    await mounted(cards, view, name => {
      if (name === "expansions_status") return new Promise(resolve => { finish = resolve; });
      throw new Error(`Unexpected command ${name}`);
    }, async ({ bridge, calls }) => {
      const original = store.state.folder.path;
      store.set({ result: { kind: "expansionInstalled", expansion: "n64", change: "add", card: view.cards[0],
        notices: [{ source: "expansion", rule: "cleanupLeft", code: "io.failed", args: {}, detail: "Synthetic old cleanup" }] } });
      await settled();
      assert(root().querySelector("#w6-result"), "The original result was not displayed");
      assert(root().querySelector("#w6-notice-0"), "The original notice was not displayed");
      equal(store.state.cardsFolder, original);
      equal(store.state.resultFolder, original);
      const oldAction = named("card.action.off", cardNodes()[0]);
      store.set({ folder: replacement });
      await settled();
      equal(cardNodes().length, 0);
      equal(root().querySelector("#w6-result"), null);
      equal(root().querySelector("#w6-notice-0"), null);
      equal(store.state.cards, null);
      equal(store.state.result, null);
      const controller = cards.createController({ bridge, checking: false, navigate: () => {} });
      try {
        const pending = controller.read({ preserveResult: true });
        await controller.cardAction("n64", "off");
        oldAction.click();
        await settled();
        equal(calls, [{ name: "expansions_status", args: { folder: replacement.path } }]);
        equal(cardNodes().length, 0);
        finish(next);
        await pending;
        await settled();
        equal(store.state.cards, next);
        equal(store.state.cardsFolder, replacement.path);
        equal(cardNodes().length, 2);
        assert(named("card.action.add", cardNodes()[0]), "The replacement's card action was not shown");
        equal(named("card.action.off", cardNodes()[0]), undefined);
        equal(root().querySelector("#w6-result"), null);
        equal(root().querySelector("#w6-notice-0"), null);
      } finally { controller.dispose(); }
    });
  });

  await test("expansions.a_late_status_from_the_old_installation_cannot_restore_its_cards", async () => {
    let finish;
    await controlled(cards, "w6-on", () => new Promise(resolve => { finish = resolve; }),
      async ({ controller, view }) => {
        const pending = controller.read();
        const replacement = { ...view.folder, path: "/synthetic/other-installation" };
        const next = fixture("w6-absent").cards;
        store.set({ folder: replacement, cards: next });
        finish(view.cards);
        await pending;
        equal(store.state.cards, next);
        equal(store.state.cardsFolder, replacement.path);
      });
  });

  await test("expansions.job_results_beat_old_same_folder_status_but_never_cross_installations", async () => {
    const task = await import(new URL("js/pages/w3.js", location.href));
    for (const differentFolder of [false, true]) {
      let finish;
      await controlled(cards, "w6-on", () => new Promise(resolve => { finish = resolve; }),
        async ({ controller, view }) => {
          const pending = controller.read();
          const returned = { ...view.cards[0], cleanupPending: true };
          const result = { kind: "expansionInstalled", expansion: "n64", change: "repair", card: returned, notices: [] };
          const job = { jobId: "j-late-expansion", from: "w7", folder: view.folder.path, kind: "expansionInstall",
            phase: null, progress: null, hold: null, finished: { outcome: "succeeded", result } };
          if (differentFolder) {
            const replacement = { ...view.folder, path: "/synthetic/other-installation" };
            const next = fixture("w6-absent").cards;
            store.set({ folder: replacement, cards: next });
          }
          const before = store.state.cards;
          store.set({ job });
          const completion = task.createController({ checking: true, navigate: () => {}, announce: () => {}, alert: () => {} });
          try { completion.sync(store.state.job); } finally { completion.dispose(); }
          finish(view.cards);
          await pending;
          if (differentFolder) {
            assert(store.state.cards === before, "The old job replaced another installation's cards");
            equal(store.state.result, null);
            equal(store.state.cardsFolder, store.state.folder.path);
          } else {
            equal(store.state.cards.find(card => card.expansion === "n64"), returned);
            equal(store.state.result, result);
            equal(store.state.cardsFolder, view.folder.path);
            equal(store.state.resultFolder, view.folder.path);
          }
        });
    }
  });

  await test("expansions.folder_refresh_reads_cards_again_without_repeating_a_confirmation", async () => {
    const view = fixture("w6-on");
    await controlled(cards, view, name => name === "expansions_status" ? view.cards : null,
      async ({ controller, calls }) => {
        controller.mount();
        await settled();
        const first = calls.filter(call => call.name === "expansions_status").length;
        store.set({ folder: copy(store.state.folder) });
        await settled();
        equal(calls.filter(call => call.name === "expansions_status").length, first + 1);
        equal(calls.filter(call => call.name === "job_start"), []);
      });
  });

  await test("expansions.successful_removal_continues_once_with_the_same_dump", async () => {
    const source = fixture("w7-fits").source;
    await controlled(cards, "w6-absent", () => null, async ({ controller, routes, view, calls }) => {
      store.set({ expansion: { ...store.state.expansion, continuation: { folder: view.folder.path, source,
        expansion: "n64", jobId: "j-removal" } },
      job: { jobId: "j-removal", kind: "expansionRemove", folder: view.folder.path, finished: {
        outcome: "succeeded", result: { kind: "expansionRemoved", expansion: "n64", card: view.cards[0] },
      } } });
      controller.mount();
      await settled();
      equal(routes, [{ id: "w7", params: { removed: true } }]);
      equal(store.state.expansion.source, source);
      equal(store.state.expansion.change, "add");
      equal(store.state.expansion.plan, null);
      equal(store.state.expansion.continuation, null);
      equal(calls, []);
    });
  });

  await test("expansions.failed_or_unrelated_removal_never_continues_an_add", async () => {
    for (const outcome of ["failed", "cancelled", "unrelated"]) {
      await controlled(cards, "w6-absent", name => name === "expansions_status" ? fixture("w6-absent").cards : null,
        async ({ controller, routes, view, calls }) => {
          store.set({ expansion: { ...store.state.expansion, continuation: { folder: view.folder.path,
            source: fixture("w7-fits").source, expansion: "n64", jobId: "j-removal" } },
          job: { jobId: outcome === "unrelated" ? "j-other" : "j-removal", kind: "expansionRemove", folder: view.folder.path,
            finished: { outcome: outcome === "unrelated" ? "succeeded" : outcome,
              result: { kind: "expansionRemoved", expansion: "n64", card: view.cards[0] } } } });
          controller.mount();
          await settled();
          equal(routes, []);
          equal(calls.filter(call => ["plan_expansion", "job_start"].includes(call.name)), []);
        });
    }
  });

  await test("expansions.result_words_report_the_native_operation_and_check", async () => {
    const checked = { tree: "extracted", intact: true, damageCount: 0 };
    const cases = [
      ...["add", "repair", "replace"].map((change, index) => [{ kind: "expansionInstalled", change },
        ["added", "repaired", "replaced"][index], "expansionInstall"]),
      [{ kind: "expansionRemoved", retired: ["extracted"] }, "removed", "expansionRemove"],
      [{ kind: "expansionRemoved", retired: ["extracted.off"], checked }, "kept", "expansionRemove"],
      [{ kind: "expansionSwitched", tree: "extracted", renamed: true }, "switchedOn", "expansionToggle"],
      [{ kind: "expansionSwitched", tree: "extracted.off", renamed: true }, "switchedOff", "expansionToggle"],
      [{ kind: "expansionChecked", checked }, "checkedWhole", "verify"],
      [{ kind: "expansionChecked", checked: { ...checked, intact: false, damageCount: 2 } }, "checkedDamaged", "verify"],
      [{ kind: "expansionRecorded" }, "adopted", "expansionAdopt"],
      [{ kind: "expansionRecorded" }, "forgotten", "expansionForget"],
    ];
    for (const [result, key, kind] of cases) {
      await window.gdlCheck.show(fixture("w6-on"));
      store.set({ result: { ...result, expansion: "n64", notices: [] }, job: { kind } });
      await settled();
      const args = { expansion: dom.A.value("expansion", "n64"), tree: dom.A.value("tree", "extracted"),
        n: dom.A.count(result.checked?.damageCount ?? 0) };
      const note = root().querySelector("#w6-result");
      assert(note?.textContent.includes(words(`page.w6.result.${key}`, args)), `The ${key} result was lost`);
      equal(window.gdlCheck.missingStrings(), []);
    }
  });

  await test("expansions.noop_results_never_claim_deletion_or_renaming", async () => {
    for (const result of [{ kind: "expansionRemoved", retired: [], checked: null },
      { kind: "expansionSwitched", tree: "extracted", renamed: false },
      { kind: "expansionSwitched", tree: "extracted.off", renamed: false }]) {
      await window.gdlCheck.show(fixture("w6-on"));
      store.set({ result: { ...result, expansion: "n64", notices: [] } });
      await settled();
      equal(root().querySelector("#w6-result"), null);
    }
    await window.gdlCheck.show(fixture("w6-conflict"));
    store.set({ result: { kind: "expansionRemoved", expansion: "n64", retired: [], notices: [],
      checked: { tree: "extracted", intact: false, damageCount: 3 } } });
    await settled();
    const note = root().querySelector("#w6-result");
    assert(note?.textContent.includes(words("page.w6.result.checkedDamaged", {
      expansion: dom.A.value("expansion", "n64"), n: dom.A.count(3) })), "The refused keep lost its recorded check");
    assert(!note.textContent.includes(words("page.w6.result.kept", { tree: dom.A.value("tree", "extracted") })),
      "A refused keep claimed to delete a tree");
  });

  await test("expansions.failed_jobs_return_their_error_without_restarting_work", async () => {
    const failure = { code: "internal", rule: "planUnknown", args: {}, actions: ["retry", "copyDetails"],
      detail: "Synthetic finished job refusal" };
    for (const [module, id, from, kind] of [[cards, "w6-on", "w6", "expansionRemove"],
      [adding, "w7-fits", "w7", "expansionInstall"]]) {
      await controlled(module, id, name => name === "expansions_status" ? fixture("w6-on").cards : null,
        async ({ controller, view, calls, routes }) => {
          store.set({ expansion: { ...store.state.expansion, expansion: "n64", cardAction: "remove", plan: null },
            job: { jobId: "j-failed", kind, from, folder: view.folder.path,
              finished: { outcome: "failed", error: failure, result: null } } });
          controller.mount();
          await settled();
          equal(controller.snapshot().error, failure);
          if (from === "w6") equal(controller.snapshot().errorExpansion, "n64");
          equal(calls.filter(call => ["plan_expansion", "plan_expansion_change", "job_start"].includes(call.name)), []);
          equal(routes, []);
        });
    }
  });

  await window.gdlCheck.show(fixture("w1"));
});

window.gdlPageTestGroups.push(async ({ test, equal, assert, dom, taskTurn }) => {
  const [keys, store, router, ipc, dialogs, items, stacks] = await Promise.all([
    import(new URL("js/keys.js", location.href)),
    import(new URL("js/store.js", location.href)),
    import(new URL("js/router.js", location.href)),
    import(new URL("js/ipc.js", location.href)),
    import(new URL("js/components/dialog.js", location.href)),
    import(new URL("js/components/item.js", location.href)),
    import(new URL("js/components/stack.js", location.href)),
  ]);
  const states = await ipc.call("selfcheck_states");
  const copy = value => JSON.parse(JSON.stringify(value));
  const fixture = id => copy(states.find(view => view.id === id));
  const root = () => document.getElementById("gdl-root");
  const settled = taskTurn;
  const press = (key, options = {}, target = window) => {
    const event = new KeyboardEvent("keydown", { key, bubbles: true, cancelable: true, ...options });
    target.dispatchEvent(event);
    return event;
  };
  const size = () => store.state.session.prefs.textSize;
  const zoom = () => document.documentElement.style.getPropertyValue("--z");
  const reply = textSize => ({ ...copy(store.state.session.prefs), textSize });
  const modalFor = onSafe => dialogs.dialog({ id: "keys-confirm", title: "page.w1.name",
    safe: "common.back", other: "common.play", onSafe, onOther: () => { throw new Error("An unsafe choice ran"); } });

  async function controlled(task, { id = "w1", answer } = {}) {
    keys.install()();
    await window.gdlCheck.show(fixture(id));
    const calls = [], announcements = [], alerts = [];
    const bridge = { call: async (name, args) => {
      calls.push({ name, args: copy(args) });
      assert(name === "prefs_set", `Unexpected keyboard command ${name}`);
      return answer ? answer(name, args, calls) : reply(args.patch.textSize);
    } };
    const stop = keys.install({ bridge,
      announce: (key, args) => announcements.push({ key, args }),
      alert: (key, args) => alerts.push({ key, args }) });
    try { await task({ calls, announcements, alerts, stop }); }
    finally {
      stop();
      await window.gdlCheck.show(fixture("w1"));
      keys.install();
    }
  }

  await test("keys.escape_closes_a_dialog_then_details_then_goes_back", () => controlled(async ({ calls }) => {
    // Install offers no disclosure of its own, so an open one of the test's stands on it.
    const region = dom.el("div", { id: "keys-escape-region" });
    const details = items.item("common.details", { focus: "keys-escape-details", expanded: true, controls: region.id,
      onActivate: () => details.setAttribute("aria-expanded", String(details.getAttribute("aria-expanded") !== "true")) });
    root().querySelector(".gdl-w2").append(details, region);
    let safe = 0;
    const modal = modalFor(() => { safe += 1; });
    root().append(modal);
    try {
      dialogs.showDialog(modal, details);
      assert(press("Escape").defaultPrevented, "Escape reached browser navigation");
      equal(safe, 1);
      equal(modal.open, false);
      assert(document.activeElement === details, "Focus did not reach the expected control");
      equal(details.getAttribute("aria-expanded"), "true");
      equal(router.current().id, "w2");
      press("Escape");
      await settled();
      equal(details.getAttribute("aria-expanded"), "false");
      equal(router.current().id, "w2");
      press("Escape");
      equal(router.current().id, "w1");
      press("Escape");
      equal(router.current().id, "w1");
      equal(calls, []);
    } finally { if (modal.open) modal.close(); modal.remove(); }
  }, { id: "w2-ready" }));

  await test("keys.escape_uses_the_pages_back_action_before_history", () => controlled(async () => {
    router.go("w17");
    equal(router.current().id, "w17");
    press("Escape");
    equal(router.current().id, "w1");
    await window.gdlCheck.show(fixture("w8"));
    equal(store.state.history, []);
    press("Escape");
    equal(router.current().id, "w5");
    await window.gdlCheck.show(fixture("w7-empty"));
    press("Escape");
    equal(router.current().id, "w6");
  }));

  await test("keys.escape_closes_the_focused_disclosure_without_losing_its_callback", () => controlled(async () => {
    const changed = [];
    function disclosure(id) {
      const text = dom.el("div", { id, tabindex: "0" }, "Synthetic detail");
      const button = items.item("common.details", { focus: id, expanded: true, controls: id,
        onActivate: () => { changed.push(id); text.hidden = true; button.setAttribute("aria-expanded", "false"); } });
      return { text, button, host: dom.el("section", {}, [button, text]) };
    }
    const first = disclosure("keys-first-detail");
    const focused = disclosure("keys-focused-detail");
    const hidden = disclosure("keys-hidden-detail");
    hidden.host.hidden = true;
    const host = dom.el("section", {}, [hidden.host, first.host, focused.host]);
    root().append(host);
    try {
      focused.text.focus();
      press("Escape");
      equal(changed, ["keys-focused-detail"]);
      assert(document.activeElement === focused.button, "Focus did not reach the expected control");
      equal(first.text.hidden, false);
      press("Escape");
      equal(changed, ["keys-focused-detail", "keys-first-detail"]);
      equal(hidden.text.hidden, false);
      equal(router.current().id, "w1");
    } finally { host.remove(); }
  }));

  await test("keys.arrows_move_within_a_stack_and_stop_at_its_ends", () => controlled(async () => {
    const first = items.item("common.play");
    const waiting = items.item("common.details", { waiting: true, describedBy: "keys-wait-reason" });
    const last = items.item("common.back");
    const group = stacks.stack([first, waiting, last, dom.el("p", { id: "keys-wait-reason" }, "Synthetic wait")]);
    root().append(group);
    try {
      first.focus();
      for (const key of ["ArrowUp", "ArrowLeft"]) {
        assert(press(key).defaultPrevented, `${key} scrolled the page`);
        assert(document.activeElement === first, "Focus did not reach the expected control");
      }
      press("ArrowDown"); assert(document.activeElement === waiting, "Focus did not reach the expected control");
      equal(waiting.disabled, false);
      press("ArrowRight"); assert(document.activeElement === last, "Focus did not reach the expected control");
      for (const key of ["ArrowDown", "ArrowRight"]) {
        assert(press(key).defaultPrevented, `${key} scrolled the page`);
        assert(document.activeElement === last, "Focus did not reach the expected control");
      }
      press("ArrowLeft"); assert(document.activeElement === waiting, "Focus did not reach the expected control");
      press("ArrowUp"); assert(document.activeElement === first, "Focus did not reach the expected control");
    } finally { group.remove(); }
  }));

  await test("keys.arrows_skip_hidden_controls_and_keep_nested_stacks_separate", () => controlled(async () => {
    const first = items.item("common.play"), last = items.item("common.back");
    const disabled = items.item("common.details"); disabled.disabled = true;
    const hidden = dom.el("div", { hidden: true }, items.item("common.details"));
    const inert = dom.el("div", {}, items.item("common.details")); inert.inert = true;
    const unspoken = dom.el("div", { "aria-hidden": "true" }, items.item("common.details"));
    const innerFirst = items.item("common.play"), innerLast = items.item("common.back");
    const inner = stacks.stack([innerFirst, innerLast]);
    const group = stacks.stack([first, disabled, hidden, inert, unspoken, inner, last]);
    const outside = dom.el("button", { type: "button" }, "Synthetic outside");
    root().append(group, outside);
    try {
      first.focus(); press("ArrowDown"); assert(document.activeElement === last, "Focus did not reach the expected control");
      press("ArrowUp"); assert(document.activeElement === first, "Focus did not reach the expected control");
      innerFirst.focus(); press("ArrowDown"); assert(document.activeElement === innerLast, "Focus did not reach the expected control");
      press("ArrowDown"); assert(document.activeElement === innerLast, "Focus did not reach the expected control");
      press("ArrowUp"); assert(document.activeElement === innerFirst, "Focus did not reach the expected control");
      press("ArrowUp"); assert(document.activeElement === innerFirst, "Focus did not reach the expected control");
      outside.focus();
      equal(press("ArrowDown").defaultPrevented, false);
      assert(document.activeElement === outside, "Focus did not reach the expected control");
    } finally { group.remove(); outside.remove(); }
  }));

  await test("keys.every_browser_key_is_cancelled", () => controlled(async ({ calls }) => {
    const shortcuts = [
      ...["F5", "F3", "F12", "F7", "BrowserBack", "BrowserForward", "BrowserRefresh"].map(key => [key, {}]),
      ...["r", "p", "f", "g", "u", "s", "o", "n", "h", "j"].map(key => [key, { ctrlKey: true }]),
      ...["R", "I", "J", "C"].map(key => [key, { ctrlKey: true, shiftKey: true }]),
      ["ArrowLeft", { altKey: true }], ["ArrowRight", { altKey: true }],
    ];
    for (const [key, modifiers] of shortcuts) {
      assert(press(key, modifiers).defaultPrevented, `${JSON.stringify([key, modifiers])} was not cancelled`);
    }
    await settled();
    equal(calls, []);
    equal(router.current().id, "w1");
  }));

  await test("keys.a_single_letter_does_nothing", () => controlled(async ({ calls }) => {
    const focused = document.activeElement;
    for (const key of "abcdefghijklmnopqrstuvwxyzABCDEFGHIJKLMNOPQRSTUVWXYZ") {
      equal(press(key).defaultPrevented, false);
      assert(document.activeElement === focused, "Focus did not reach the expected control");
    }
    await settled();
    equal(router.current().id, "w1");
    equal(calls, []);
  }));

  await test("keys.a_waiting_item_does_nothing_when_pressed", () => controlled(async ({ calls }) => {
    let activated = 0;
    const button = items.item("common.play", { waiting: true, describedBy: "keys-waiting-reason",
      onActivate: () => { activated += 1; } });
    const group = stacks.stack([button, dom.el("p", { id: "keys-waiting-reason" }, "Synthetic wait")]);
    root().append(group);
    try {
      button.focus();
      equal(button.disabled, false);
      for (const key of ["Enter", " "]) equal(press(key, {}, button).defaultPrevented, false);
      button.click();
      equal(activated, 0);
      assert(document.activeElement === button, "Focus did not reach the expected control");
      equal(calls, []);
    } finally { group.remove(); }
  }));

  await test("keys.native_activation_tab_and_text_selection_keep_their_defaults", () => controlled(async ({ calls }) => {
    let activated = 0;
    const button = items.item("common.play", { onActivate: () => { activated += 1; } });
    root().append(button);
    try {
      button.focus();
      for (const [key, modifiers] of [["Enter", {}], [" ", {}], ["Tab", {}], ["Tab", { shiftKey: true }],
        ["a", { ctrlKey: true }], ["c", { ctrlKey: true }], ["v", { ctrlKey: true }], ["x", { ctrlKey: true }],
        ["ArrowLeft", { shiftKey: true }], ["ArrowRight", { ctrlKey: true }]]) {
        equal(press(key, modifiers, button).defaultPrevented, false);
      }
      equal(activated, 0);
      button.click(); equal(activated, 1);
      equal(calls, []);
    } finally { button.remove(); }
  }));

  await test("keys.control_page_keys_switch_only_the_visible_ribbon", () => controlled(async ({ calls }) => {
    assert(press("PageDown", { ctrlKey: true }).defaultPrevented, "The visible ribbon did not take Page Down");
    equal(router.current().id, "w6");
    assert(press("PageUp", { ctrlKey: true }).defaultPrevented, "The visible ribbon did not take Page Up");
    equal(router.current().id, "w5");
    press("PageUp", { ctrlKey: true }); equal(router.current().id, "w6");
    press("PageDown", { ctrlKey: true }); equal(router.current().id, "w5");
    const ribbon = root().querySelector(".gdl-bar .gdl-nav");
    ribbon.hidden = true;
    equal(press("PageDown", { ctrlKey: true }).defaultPrevented, false);
    equal(router.current().id, "w5");
    ribbon.hidden = false;
    const modal = modalFor(() => {});
    root().append(modal);
    try {
      dialogs.showDialog(modal);
      equal(press("PageDown", { ctrlKey: true }).defaultPrevented, false);
      equal(router.current().id, "w5");
    } finally { if (modal.open) modal.close(); modal.remove(); }
    await window.gdlCheck.show(fixture("w5-expansions-hidden"));
    equal(root().querySelector(".gdl-nav"), null);
    equal(press("PageDown", { ctrlKey: true }).defaultPrevented, false);
    equal(router.current().id, "w5");
    router.go("w17");
    equal(press("PageUp", { ctrlKey: true }).defaultPrevented, false);
    equal(router.current().id, "w17");
    equal(calls, []);
  }, { id: "w5-launch" }));

  await test("keys.ctrl_plus_asks_for_the_next_text_size", () => controlled(async ({ calls, stop }) => {
    assert(keys.install() === stop, "Installing twice replaced the active listener");
    equal(size(), 1);
    assert(press("+", { ctrlKey: true, shiftKey: true }).defaultPrevented, "Plus reached browser zoom");
    await settled();
    equal(calls, [{ name: "prefs_set", args: { patch: { textSize: 1.25 } } }]);
    equal(size(), 1.25);
    equal(zoom(), "1.25");
    press("=", { ctrlKey: true }); await settled();
    equal(calls[1].args, { patch: { textSize: 1.5 } });
    equal(size(), 1.5);
  }));

  await test("keys.minus_reset_and_the_endpoints_use_the_supplied_sizes", () => controlled(async ({ calls }) => {
    store.set({ session: { ...store.state.session, prefs: { ...reply(1), textSizes: [1, 1.5, 2] } } });
    press("-", { ctrlKey: true }); press("0", { ctrlKey: true }); await settled();
    equal(calls, []);
    press("=", { ctrlKey: true }); await settled(); equal(size(), 1.5);
    press("=", { ctrlKey: true }); await settled(); equal(size(), 2);
    press("+", { ctrlKey: true }); await settled(); equal(calls.length, 2);
    press("-", { ctrlKey: true }); await settled(); equal(size(), 1.5);
    press("0", { ctrlKey: true }); await settled(); equal(size(), 1);
    equal(calls.map(call => call.args.patch.textSize), [1.5, 2, 1.5, 1]);
    equal(zoom(), "1");
  }));

  await test("keys.rapid_size_keys_wait_for_each_confirmed_reply", async () => {
    const pending = [];
    await controlled(async ({ calls, stop }) => {
      try {
        press("+", { ctrlKey: true }); press("+", { ctrlKey: true }); press("-", { ctrlKey: true });
        await settled(); equal(calls.map(call => call.args.patch.textSize), [1.25]);
        pending.shift()(reply(1.25)); await settled();
        equal(calls.map(call => call.args.patch.textSize), [1.25, 1.5]);
        pending.shift()(reply(1.5)); await settled();
        equal(calls.map(call => call.args.patch.textSize), [1.25, 1.5, 1.25]);
        pending.shift()(reply(1.25)); await settled();
        equal(size(), 1.25); equal(zoom(), "1.25");
      } finally { stop(); for (const resolve of pending.splice(0)) resolve(reply(size())); }
    }, { answer: () => new Promise(resolve => pending.push(resolve)) });
  });

  await test("keys.the_returned_size_wins_and_read_only_sizes_are_announced", () => controlled(async ({ calls, announcements }) => {
    press("+", { ctrlKey: true }); await settled();
    equal(calls[0].args.patch.textSize, 1.25);
    equal(size(), 1.5); equal(zoom(), "1.5");
    equal(store.state.session.prefs.readOnly, true);
    equal(store.state.session.prefs.writable, false);
    equal(store.state.ui.textSizeNotKept, true);
    equal(announcements.map(value => value.key), ["common.textSizeNotKept"]);
    press("+", { ctrlKey: true }); await settled();
    equal(calls[1].args.patch.textSize, 1.75);
    equal(size(), 1.75);
    equal(store.state.ui.textSizeNotKept, false);
    equal(announcements.length, 1);
  }, { answer: (_name, args, calls) => calls.length === 1
    ? { ...reply(1.5), writable: false, readOnly: true } : { ...reply(args.patch.textSize), writable: true, readOnly: false } }));

  await test("keys.a_refused_size_keeps_the_last_size_and_does_not_poison_the_queue", () => controlled(async ({ calls, alerts }) => {
    press("+", { ctrlKey: true }); await settled();
    equal(size(), 1); equal(zoom(), "1");
    equal(alerts.length, 1);
    equal(alerts[0].key, ["error.io.failed.prefsBusy.title", "error.io.failed.title"]);
    press("+", { ctrlKey: true }); await settled();
    equal(calls.map(call => call.args.patch.textSize), [1.25, 1.25]);
    equal(size(), 1.25); equal(zoom(), "1.25");
    equal(alerts.length, 1);
  }, { answer: (_name, args, calls) => {
    if (calls.length === 1) throw { code: "io.failed", rule: "prefsBusy", args: {}, actions: [], detail: "Synthetic refusal" };
    return reply(args.patch.textSize);
  } }));

  await test("keys.modified_or_composing_actions_do_not_change_the_page", () => controlled(async ({ calls }) => {
    for (const options of [{ ctrlKey: true, altKey: true }, { ctrlKey: true, metaKey: true },
      { ctrlKey: true, isComposing: true }, {}]) equal(press("+", options).defaultPrevented, false);
    const cancelled = new KeyboardEvent("keydown", { key: "+", ctrlKey: true, cancelable: true });
    cancelled.preventDefault(); window.dispatchEvent(cancelled);
    for (const options of [{ ctrlKey: true }, { altKey: true }, { shiftKey: true }, { metaKey: true },
      { isComposing: true }]) equal(press("Escape", options).defaultPrevented, false);
    await settled();
    equal(calls, []); equal(size(), 1); equal(router.current().id, "w1");
  }));

  await test("keys.teardown_discards_queued_sizes_and_late_replies", async () => {
    let complete;
    await controlled(async ({ calls, announcements, alerts, stop }) => {
      try {
        press("+", { ctrlKey: true }); press("+", { ctrlKey: true });
        await settled(); equal(calls.length, 1);
        stop();
        complete({ ...reply(1.25), readOnly: true, writable: false });
        await settled();
        equal(size(), 1); equal(zoom(), "1"); equal(calls.length, 1);
        equal(announcements, []); equal(alerts, []);
        equal(press("F5").defaultPrevented, false);
        equal(press("+", { ctrlKey: true }).defaultPrevented, false);
      } finally { complete?.(reply(1)); }
    }, { answer: () => new Promise(resolve => { complete = resolve; }) });
  });
});

window.gdlPageTestGroups.push(async ({ test, equal, assert, dom, taskTurn }) => {
  const [store, router, ipc, frame, dialogs] = await Promise.all([
    import(new URL("js/store.js", location.href)),
    import(new URL("js/router.js", location.href)),
    import(new URL("js/ipc.js", location.href)),
    import(new URL("js/window-frame.js", location.href)),
    import(new URL("js/components/dialog.js", location.href)),
  ]);
  /** The pointer target every control keeps, here the window menu's items. */
  const TARGET = 44;
  const states = await ipc.call("selfcheck_states");
  const copy = value => JSON.parse(JSON.stringify(value));
  const fixture = id => copy(states.find(view => view.id === id));
  const root = () => document.getElementById("gdl-root");
  const main = () => root().querySelector(":scope > main");
  const fold = () => main().querySelector(":scope > .gdl-fold");
  const menus = () => [...document.querySelectorAll(".gdl-window-menu")];
  const items = () => [...(menus()[0]?.querySelectorAll('[role="menuitem"]') ?? [])];
  const words = key => dom.say(dom.el("span"), key).textContent;
  const noLayout = () => innerWidth === 0 && innerHeight === 0;
  const settled = taskTurn;
  const press = (key, options = {}) => {
    const event = new KeyboardEvent("keydown", { key, bubbles: true, cancelable: true, ...options });
    window.dispatchEvent(event);
    return event;
  };
  const rightClick = (target, clientX = 0, clientY = 0) => {
    const event = new MouseEvent("contextmenu", { bubbles: true, cancelable: true, button: 2, clientX, clientY });
    target.dispatchEvent(event);
    return event;
  };
  const pointerDown = (target, options) => {
    const event = new PointerEvent("pointerdown", { bubbles: true, cancelable: true, pointerType: "mouse", ...options });
    target.dispatchEvent(event);
    return event;
  };
  const asked = before => ipc.calls().slice(before).map(call => call.name);
  /** A page whose refusal has a disclosure, and that disclosure opened: the menu must leave it open. */
  const DISCLOSING = "w14-gameMissing";
  function openDisclosure() {
    const details = root().querySelector(".gdl-details[aria-expanded]");
    assert(details, "The fixture has no disclosure");
    if (details.getAttribute("aria-expanded") !== "true") details.click();
    equal(details.getAttribute("aria-expanded"), "true");
    return details;
  }
  /** Each test leaves no menu open and the welcome page shown. */
  async function shown(id, task) {
    await window.gdlCheck.show(fixture(id));
    try { return await task(); }
    finally {
      frame.closeWindowMenu();
      await window.gdlCheck.show(fixture("w1"));
    }
  }

  await test("frame.right_click_on_the_fold_offers_minimise_and_close", () => shown("w1", () => {
    const target = fold();
    assert(target, "The sheet has no fold over its top roll");
    equal(target.getAttribute("aria-hidden"), "true");
    const box = target.getBoundingClientRect();
    const event = rightClick(target, box.left + box.width / 2, box.top + box.height / 2);
    assert(event.defaultPrevented, "The browser's own menu was not cancelled");
    equal(menus().length, 1);
    const menu = menus()[0];
    equal(menu.getAttribute("role"), "menu");
    equal(menu.getAttribute("aria-label"), words("window.menu.label"));
    assert(menu.parentElement === root(), "The menu is not drawn beside the sheet");
    equal(items().map(item => [item.localName, item.getAttribute("role"), item.textContent]),
      [["button", "menuitem", words("window.menu.minimise")], ["button", "menuitem", words("common.close")]]);
    assert(!/maxim/i.test(menu.textContent), "The menu offers to maximise");
    assert(document.activeElement === items()[0], "The menu did not take focus");
    if (noLayout()) return "menu place skipped: no layout";
    // A right-click opens the menu where the pointer is.
    const placed = menu.getBoundingClientRect();
    assert(Math.abs(placed.left - (box.left + box.width / 2)) <= 1 && Math.abs(placed.top - (box.top + box.height / 2)) <= 1,
      `The menu opened at ${placed.left},${placed.top}, not at the pointer`);
  }));

  await test("frame.the_menu_stays_on_the_paper", () => shown("w1", () => {
    if (noLayout()) return "skipped: no layout";
    const bar = () => main().querySelector(":scope > .gdl-bar").getBoundingClientRect();
    const sheet = () => main().getBoundingClientRect();
    const style = getComputedStyle(main());
    const art = [...main().querySelectorAll(":scope > .gdl-art")];
    try {
      // Forced colours hide the art, and the menu still opens on the paper, at the pointer's end.
      for (const hidden of [false, true]) {
        for (const node of art) node.hidden = hidden;
        const edge = fold().getBoundingClientRect();
        rightClick(fold(), edge.right - 2, edge.top + edge.height / 2);
        const placed = menus()[0].getBoundingClientRect();
        assert(placed.left >= bar().left - 1 && placed.right <= bar().right + 1,
          `The menu reaches past the paper's torn edge: ${placed.left}-${placed.right}px beside the bar's ${bar().left}-${bar().right}px`);
        assert(placed.top >= sheet().top + parseFloat(style.paddingTop)
          && placed.bottom <= sheet().bottom - parseFloat(style.paddingBottom), "The menu left the sheet");
        assert(placed.left > bar().left + 1, "The menu was not placed at the pointer's end of the fold");
        frame.closeWindowMenu();
      }
    } finally { for (const node of art) node.hidden = false; }
  }));

  await test("frame.right_click_elsewhere_stays_cancelled", () => shown("w5-launch", () => {
    const sheet = main();
    for (const target of [document.body, root(), sheet, sheet.querySelector(":scope > .gdl-art > .gdl-lip"),
      sheet.querySelector(":scope > .gdl-bar"), sheet.querySelector(":scope > .gdl-scroller")]) {
      assert(target, "A part of the sheet is missing");
      assert(rightClick(target).defaultPrevented, `The browser's menu opened over ${target.className || target.localName}`);
      equal(menus().length, 0);
    }
    for (const button of [0, 1, 2, 3, 4]) {
      const mouse = new MouseEvent("mouseup", { bubbles: true, cancelable: true, button });
      root().dispatchEvent(mouse);
      equal(mouse.defaultPrevented, button === 3 || button === 4);
    }
  }));

  await test("frame.the_menu_follows_the_menu_pattern", () => shown(DISCLOSING, () => {
    const details = openDisclosure();
    const open = () => {
      details.focus();
      rightClick(fold());
      equal(menus().length, 1);
      assert(document.activeElement === items()[0], "The menu did not take focus");
    };
    open();
    const [minimise, close] = items();
    if (!noLayout()) {
      for (const item of items()) {
        const box = item.getBoundingClientRect();
        assert(box.height >= TARGET && box.width >= TARGET, `A menu item is ${box.width}×${box.height}`);
      }
    }
    for (const [key, expected] of [["ArrowDown", close], ["ArrowDown", minimise], ["ArrowUp", close],
      ["ArrowUp", minimise], ["End", close], ["Home", minimise]]) {
      assert(press(key).defaultPrevented, `${key} reached the page`);
      assert(document.activeElement === expected, `${key} did not reach the expected item`);
    }
    // Enter and Space are the buttons' own activation.
    for (const key of ["Enter", " "]) equal(press(key).defaultPrevented, false);
    equal(menus().length, 1);
    assert(press("Escape").defaultPrevented, "Escape reached the browser");
    equal(menus().length, 0);
    assert(document.activeElement === details, "Escape did not return focus");
    equal(router.current().id, "w14");
    assert(details.isConnected, "The menu's end redrew the page");
    equal(details.getAttribute("aria-expanded"), "true");
    for (const shiftKey of [false, true]) {
      open();
      assert(press("Tab", { shiftKey }).defaultPrevented, "Tab left the open menu");
      equal(menus().length, 0);
      assert(document.activeElement === details, "Tab did not return focus");
    }
    open();
    pointerDown(items()[1], { button: 0, isPrimary: true });
    equal(menus().length, 1);
    pointerDown(main().querySelector(":scope > .gdl-scroller"), { button: 0, isPrimary: true });
    equal(menus().length, 0);
    assert(document.activeElement === details, "A press elsewhere did not return focus");
    open();
    router.go("w17");
    equal(router.current().id, "w17");
    equal(menus().length, 0);
    if (noLayout()) return "item sizes skipped: no layout";
  }));

  await test("frame.its_items_ask_minimise_and_close", () => shown("w1", async () => {
    const before = ipc.calls().length;
    for (const index of [0, 1]) {
      rightClick(fold());
      items()[index].click();
      equal(menus().length, 0);
      await settled();
    }
    equal(ipc.calls().slice(before), [{ name: "window_minimize", args: {} }, { name: "window_close", args: {} }]);
  }));

  await test("frame.a_primary_press_on_the_fold_asks_to_move", () => shown("w5-launch", () => {
    const before = ipc.calls().length;
    assert(pointerDown(fold(), { button: 0, isPrimary: true }).defaultPrevented,
      "The press kept its default and could select the page's words");
    equal(asked(before), ["window_drag"]);
    for (const options of [{ button: 2, isPrimary: true }, { button: 1, isPrimary: true },
      { button: 0, isPrimary: false }]) equal(pointerDown(fold(), options).defaultPrevented, false);
    for (const part of [":scope > .gdl-bar", ":scope > .gdl-scroller", ":scope > .gdl-art > .gdl-lip"]) {
      pointerDown(main().querySelector(part), { button: 0, isPrimary: true });
    }
    // A double press is two presses: the window is never maximised from its fold.
    fold().dispatchEvent(new MouseEvent("dblclick", { bubbles: true, cancelable: true, button: 0, detail: 2 }));
    equal(asked(before), ["window_drag"]);
  }));

  await test("frame.the_keyboard_opens_the_menu_at_the_fold", () => shown("w1", () => {
    const heading = root().querySelector("h1");
    for (const [key, options] of [["ContextMenu", {}], ["F10", { shiftKey: true }], [" ", { altKey: true }]]) {
      heading.focus();
      assert(press(key, options).defaultPrevented, `${key} did not open the menu`);
      equal(menus().length, 1);
      assert(document.activeElement === items()[0], `${key} did not focus the first item`);
      if (!noLayout()) {
        // The keys open the menu at the fold, at the paper's own left edge under the words' start.
        const bar = main().querySelector(":scope > .gdl-bar").getBoundingClientRect();
        const box = menus()[0].getBoundingClientRect();
        assert(Math.abs(box.left - bar.left) <= 1 && box.right <= bar.right + 1,
          `${key} opened the menu at ${box.left}px, not at the paper's left edge ${bar.left}px`);
        assert(box.top <= fold().getBoundingClientRect().bottom, `${key} opened the menu below the fold`);
      }
      press("Escape");
      equal(menus().length, 0);
      assert(document.activeElement === heading, `${key}'s menu did not return focus`);
    }
    for (const [key, options] of [["F10", {}], ["ContextMenu", { ctrlKey: true }], [" ", {}]]) {
      equal(press(key, options).defaultPrevented, false);
      equal(menus().length, 0);
    }
    equal(router.current().id, "w1");
    if (noLayout()) return "menu place skipped: no layout";
  }));

  await test("frame.no_menu_while_a_dialog_is_open", () => shown("w1", () => {
    const modal = dialogs.dialog({ id: "frame-confirm", title: "page.w1.name", safe: "common.back", onSafe: () => {} });
    root().append(modal);
    try {
      dialogs.showDialog(modal);
      const holding = document.activeElement;
      assert(modal.contains(holding), "The dialog did not take focus");
      assert(rightClick(fold()).defaultPrevented, "The browser's menu opened behind the dialog");
      equal(menus().length, 0);
      for (const [key, options] of [["ContextMenu", {}], ["F10", { shiftKey: true }], [" ", { altKey: true }]]) {
        press(key, options);
        equal(menus().length, 0);
      }
      assert(modal.open, "The dialog closed");
      assert(document.activeElement === holding, "The dialog lost its focus");
    } finally { if (modal.open) modal.close(); modal.remove(); }
  }));

  await test("frame.a_right_click_returns_focus_where_the_press_found_it", () => shown(DISCLOSING, () => {
    const details = openDisclosure();
    details.focus();
    // The engine moves focus off the page on a secondary press, before the context menu arrives.
    assert(!pointerDown(fold(), { button: 2, isPrimary: true }).defaultPrevented, "The secondary press was cancelled");
    details.blur();
    rightClick(fold());
    equal(menus().length, 1);
    assert(document.activeElement === items()[0], "The menu did not take focus");
    press("Escape");
    equal(menus().length, 0);
    assert(document.activeElement === details, "The menu returned focus to where the press left it");
    // A keyboard request later keeps no press's control: it returns to what has focus then.
    const heading = root().querySelector("h1");
    heading.focus();
    press("ContextMenu");
    press("Escape");
    assert(document.activeElement === heading, "A keyboard menu returned focus to an earlier press's control");
  }));

  await test("frame.a_dialog_closes_the_open_menu", () => shown("w1", () => {
    let safe = 0;
    const modal = dialogs.dialog({ id: "frame-late-confirm", title: "page.w1.name", safe: "common.back",
      onSafe: () => { safe += 1; } });
    root().append(modal);
    try {
      const heading = root().querySelector("h1");
      heading.focus();
      rightClick(fold());
      equal(menus().length, 1);
      // A dialog that opens while the menu is open, as a page's does once a plan arrives.
      dialogs.showDialog(modal);
      equal(menus().length, 0);
      assert(modal.contains(document.activeElement), "The dialog did not take focus");
      assert(press("Escape").defaultPrevented, "Escape reached the browser");
      equal([modal.open, safe], [false, 1]);
      assert(document.activeElement === heading, "The dialog did not return focus to the page");
    } finally { if (modal.open) modal.close(); modal.remove(); }
  }));

  await test("frame.a_refused_window_command_is_announced", () => shown("w1", async () => {
    const refusal = { code: "io.failed", rule: "io", args: {}, actions: [], detail: "Synthetic refusal" };
    const bridge = { call: async () => { throw refusal; } };
    const reports = [];
    const report = keys => reports.push(keys);
    const expected = ["error.io.failed.io.title", "error.io.failed.title"];
    for (const index of [0, 1]) {
      assert(frame.openWindowMenu(null, { bridge, report }), "The menu did not open");
      items()[index].click();
      await settled();
    }
    // A fold of its own, so that the page's fold and its native bridge are left alone.
    const scratch = dom.el("main", {}, [dom.el("div", { class: "gdl-fold" })]);
    frame.bindFold(scratch, { bridge, report });
    pointerDown(scratch.firstElementChild, { button: 0, isPrimary: true });
    await settled();
    equal(reports, [expected, expected, expected]);
  }));
});

window.gdlPageTestGroups.push(async ({ test, equal, assert, taskTurn }) => {
  const started = performance.now();
  const LAYOUT_SETTLE_WAIT = 500;
  const LAYOUT_SETTLE_TICK = 10;
  /** The narrow window class of modes.css, where the actions end the words. */
  const NARROW_QUERY = "(max-width: 600px), (max-height: 400px)";
  const ipc = await import(new URL("js/ipc.js", location.href));
  const passes = [
    { width: 1080, height: 700, zoom: 1 },
    { width: 1080, height: 700, zoom: 1.25 },
    { width: 1080, height: 700, zoom: 1.5 },
    { width: 1080, height: 700, zoom: 1.75 },
    { width: 1080, height: 700, zoom: 2 },
    { width: 720, height: 467, zoom: 1 },
    { width: 720, height: 467, zoom: 2.25 },
  ];
  const initialZoom = Number(getComputedStyle(document.documentElement).getPropertyValue("--z")) || 1;
  const original = { width: Math.round(innerWidth * initialZoom) || passes[0].width,
    height: Math.round(innerHeight * initialZoom) || passes[0].height, zoom: 1 };
  const baselines = new Map();
  const noLayout = () => innerWidth === 0 && innerHeight === 0;
  const turn = taskTurn;
  let states = [];

  async function resize(pass) {
    // This injected script alone can ask the check-only command to resize the hidden window.
    await window.__TAURI__.core.invoke("selfcheck_layout", pass);
    document.documentElement.style.setProperty("--z", String(pass.zoom));
    await turn();
    const matches = () => Math.abs(innerWidth - pass.width / pass.zoom) <= 1
      && Math.abs(innerHeight - pass.height / pass.zoom) <= 1;
    const deadline = performance.now() + LAYOUT_SETTLE_WAIT;
    while (!noLayout() && !matches() && performance.now() < deadline) {
      await new Promise(resolve => setTimeout(resolve, LAYOUT_SETTLE_TICK));
    }
    if (!noLayout()) {
      assert(matches(),
      `Requested ${pass.width}×${pass.height} at ${pass.zoom}; viewport is ${innerWidth}×${innerHeight}`);
    }
  }

  try {
    const loaded = await test("layout.states_are_available", async () => {
      states = await ipc.call("selfcheck_states");
      assert(Array.isArray(states) && states.length > 0, "No page states were supplied");
    });
    if (!loaded.passed) return;
    for (const pass of passes) {
      const prefix = `layout.${pass.width}x${pass.height}-z${String(pass.zoom).replace(".", "_")}`;
      const shownActs = () => document.querySelector("#gdl-root > main .gdl-acts");
      let held = null;
      let wasNarrow = null;
      const resized = await test(`${prefix}.window_size_and_zoom_are_applied`, async () => {
        // A page with focused actions stays shown across the resize, which they must follow.
        await window.gdlCheck.show(states.find(state => state.id === "w2-ready"));
        const action = shownActs()?.querySelector("[data-focus]");
        action?.focus({ preventScroll: true });
        held = document.activeElement === action ? action.dataset.focus : null;
        wasNarrow = matchMedia(NARROW_QUERY).matches;
        await resize(pass);
      });
      await test(`${prefix}.the_actions_follow_the_window_class`, async () => {
        assert(resized.passed, resized.detail);
        const acts = shownActs();
        assert(acts && held, "The shown page has no focused actions");
        const scroller = acts.closest("main").querySelector(":scope > .gdl-scroller");
        const inside = () => acts.parentElement === scroller;
        const deadline = performance.now() + LAYOUT_SETTLE_WAIT;
        while (inside() !== matchMedia(NARROW_QUERY).matches && performance.now() < deadline) {
          await new Promise(resolve => setTimeout(resolve, LAYOUT_SETTLE_TICK));
        }
        equal(inside(), matchMedia(NARROW_QUERY).matches);
        equal(document.activeElement?.dataset.focus, held);
        if (inside() && !wasNarrow && !noLayout()) {
          // Moved to the words' end by this resize, the focused action is scrolled into the scroller's view.
          const focused = document.activeElement.getBoundingClientRect();
          const view = scroller.getBoundingClientRect();
          assert(focused.top >= view.top - 1 && focused.bottom <= view.bottom + 1,
            `The focused action lies at ${focused.top}-${focused.bottom}px, outside the scroller's ${view.top}-${view.bottom}px`);
        }
        // A view with no size always matches the narrow class, so no change of class is tried there.
        if (noLayout()) return "class change skipped: no layout";
      });
      if (matchMedia(NARROW_QUERY).matches) {
        await test(`${prefix}.a_number_leading_path_component_wraps`, async () => {
          assert(resized.passed, resized.detail);
          const view = JSON.parse(JSON.stringify(states.find(state => state.id === "w5-launch")));
          const path = `/synthetic/1 ${"a".repeat(120)}/game`;
          view.folder.folders.game = path;
          await window.gdlCheck.show(view);
          document.documentElement.style.setProperty("--z", String(pass.zoom));
          await turn();
          assert([...document.querySelectorAll(".gdl-path")].some(node => node.textContent === path),
            "The long path's characters were changed");
          if (noLayout()) return "skipped: no layout";
          const audit = window.gdlCheck.audit();
          equal(audit.sidewaysScroll, []);
          equal(audit.wordsOutsideSheet, []);
          equal(audit.wordsOutsideFloor, []);
        });
      }
      for (const view of states) {
        let audit = null;
        let skipped = false;
        let narrow = false;
        const baselineKey = `${pass.width}x${pass.height}.${view.id}`;
        const rendered = await test(`${prefix}.${view.id}.the_state_is_rendered`, async () => {
          assert(resized.passed, resized.detail);
          await window.gdlCheck.show(view);
          // Showing a fixture restores its saved size; each pass supplies its own size afterwards.
          document.documentElement.style.setProperty("--z", String(pass.zoom));
          await turn();
          skipped = noLayout();
          if (skipped) return "skipped: no layout";
          audit = window.gdlCheck.audit();
          assert(audit.layout, `A ${innerWidth}×${innerHeight} viewport had no sheet layout`);
          narrow = matchMedia(NARROW_QUERY).matches;
          if (pass.zoom === 1) baselines.set(baselineKey, audit.bodySize);
        });
        const measurements = [
          ["targets_are_44_px", () => equal(audit.missedTargets, [])],
          ["nothing_scrolls_sideways", () => {
            equal(audit.sidewaysScroll, []);
            equal(audit.wordsOutsideSheet, []);
          }],
          ["the_words_keep_their_css_size", () => {
            assert(baselines.has(baselineKey), "The size-one baseline was not measured");
            const baseline = baselines.get(baselineKey);
            if (baseline === null) equal(audit.bodySize, null);
            else assert(Number.isFinite(audit.bodySize) && baseline > 0
              && Math.abs(audit.bodySize - baseline) <= 0.5,
            `Body size ${audit.bodySize}px differs from ${baseline}px at size one`);
          }],
          ["the_document_never_scrolls", () => {
            assert(audit.documentOverflow.width <= 1 && audit.documentOverflow.height <= 1,
              `The page overflows its ${innerWidth}×${innerHeight} viewport by ${JSON.stringify(audit.documentOverflow)}`);
          }],
          ["scrollbars_stay_on_the_paper", () => equal(audit.scrollbarsOffPaper, [])],
          ["no_word_the_paper_has_room_for_is_broken", () => equal(audit.splitWords, [])],
          ["the_top_roll_answers_the_window_menu", () => {
            // An open dialog holds the pointer, and the menu is not offered behind it.
            if (audit.foldMisses === null) return;
            equal(audit.foldMisses, []);
            equal(audit.underFold, []);
          }],
          ["the_scroller_shows_two_lines", () => {
            if (audit.twoLines !== null) assert(Number.isFinite(audit.twoLines)
              && audit.scrollerHeight >= audit.twoLines,
            `Scroller ${audit.scrollerHeight}px is shorter than two lines (${audit.twoLines}px)`);
          }],
          ["a_dialog_shows_two_lines_of_its_words", () => {
            if (audit.dialogTwoLines !== null) assert(Number.isFinite(audit.dialogTwoLines)
              && audit.dialogHeight >= audit.dialogTwoLines,
            `The dialog's words have ${audit.dialogHeight}px, less than two lines (${audit.dialogTwoLines}px)`);
          }],
          ["the_actions_stay_on_the_sheet", () => {
            if (audit.actionsBottom === null) return;
            // A narrow window ends the words with the actions rather than pinning them over the words.
            equal(audit.actsInScroller, narrow);
            // They end exactly at the inset above the paper's bottom; layout rounds to its own grid.
            assert(audit.actionsBottom <= audit.paperBottom + 1,
              `Actions end at ${audit.actionsBottom}px, after the paper's ${audit.paperBottom}px`);
          }],
          ["words_lie_inside_their_floor", () => equal(audit.wordsOutsideFloor, [])],
          ["every_marble_is_24px_or_more", () => {
            const small = audit.marbleSizes.filter(value => !Number.isFinite(value.size) || value.size < 24);
            assert(small.length === 0, `Marble below 24px: ${JSON.stringify(small)}`);
          }],
        ];
        for (const [name, measure] of measurements) {
          await test(`${prefix}.${view.id}.${name}`, () => {
            assert(rendered.passed, rendered.detail);
            if (skipped) return "skipped: no layout";
            measure();
          });
        }
      }
    }
  } finally {
    await test("layout.the_window_returns_to_its_size_and_text_size_one", async () => {
      try {
        await resize(original);
        const first = states.find(view => view.id === "w1");
        if (first) await window.gdlCheck.show(first);
      } finally { document.documentElement.style.setProperty("--z", "1"); }
    });
    await test("layout.elapsed_time", () => `${Math.round(performance.now() - started)} ms`);
  }
});

window.gdlPageTestGroups.push(async ({ test, equal, assert, dom, taskTurn }) => {
  const [store, router, ipc, recovery] = await Promise.all([
    import(new URL("js/store.js", location.href)), import(new URL("js/router.js", location.href)),
    import(new URL("js/ipc.js", location.href)), import(new URL("js/pages/w13.js", location.href)),
  ]);
  const states = await ipc.call("selfcheck_states");
  const copy = value => JSON.parse(JSON.stringify(value));
  const fixture = id => copy(states.find(view => view.id === id));
  const control = id => document.querySelector(`#gdl-root [data-focus="${id}"]`);
  const settled = taskTurn;
  const words = key => dom.say(dom.el("span"), key).textContent;

  await test("recovery.failed_play_and_stopped_recovery_have_distinguishable_retries", async () => {
    const view = fixture("w13-stopped");
    view.folder = { ...view.session.start, canPlay: true };
    const failure = { code: "game.startFailed", rule: "start", args: {},
      actions: ["retry", "openLog", "copyDetails"], detail: "The synthetic game start was refused" };
    const calls = [];
    const bridge = { channel: handler => ({ onmessage: handler }), call: async (name, args) => {
      calls.push({ name, args });
      if (name === "game_launch") throw failure;
      if (name === "plan_recover") return { planId: "retry-recovery", folder: view.folder.path,
        phases: view.events[0].phases };
      if (name === "job_start") return { jobId: "retried-recovery" };
      throw new Error(`Unexpected ${name}`);
    } };
    const id = "recovery-retry-description-test";
    const remove = router.register(id, { ...recovery,
      render: state => ({ ...recovery.render({ ...state, bridge, checking: true }), id }) });
    try {
      await window.gdlCheck.show({ ...view, page: id });
      control("w13-play").click();
      await settled();
      const playRetry = control("w13-control-error-retry");
      const recoverRetry = control("w13-retry");
      const description = button => (button.getAttribute("aria-describedby") ?? "")
        .split(/\s+/).filter(Boolean).map(value => document.getElementById(value)?.textContent ?? "").join(" ");
      assert(playRetry && recoverRetry, "Both failed operations must remain retryable");
      assert(description(playRetry).includes(words("error.game.startFailed.title")), "The Play retry lost its operation");
      equal(description(recoverRetry), words("page.w13.stopped"));
      assert(description(playRetry) !== description(recoverRetry), "The retries sound identical");
      equal(window.gdlCheck.audit().duplicateNames, []);
      playRetry.click();
      await settled();
      equal(calls.map(call => call.name), ["game_launch", "game_launch"]);
      control("w13-retry").click();
      await settled();
      equal(calls.map(call => call.name), ["game_launch", "game_launch", "plan_recover", "job_start"]);
      equal(calls[2].args, { folder: view.folder.path });
      equal(calls[3].args.planId, "retry-recovery");
    } finally { router.go("w1"); remove(); await window.gdlCheck.show(fixture("w1")); }
  });
});
window.gdlPageTestGroups.push(async ({ test, equal, assert, dom, taskTurn }) => {
  const [store, router, ipc, recovery, folders] = await Promise.all([
    import(new URL("js/store.js", location.href)), import(new URL("js/router.js", location.href)),
    import(new URL("js/ipc.js", location.href)), import(new URL("js/pages/w13.js", location.href)),
    import(new URL("js/pages/w14.js", location.href)),
  ]);
  const states = await ipc.call("selfcheck_states");
  const copy = value => JSON.parse(JSON.stringify(value));
  const fixture = id => copy(states.find(view => view.id === id));
  const control = id => document.querySelector(`#gdl-root [data-focus="${id}"]`);
  const settled = taskTurn;
  const runningWords = dom.say(dom.el("span"), "page.w5.gameRunning").textContent;
  const assertWaiting = button => {
    assert(button, "The offered Play action disappeared");
    equal(button.getAttribute("aria-disabled"), "true");
    assert(!button.disabled && button.tabIndex >= 0, "Waiting Play left the keyboard order");
    const descriptions = (button.getAttribute("aria-describedby") ?? "").split(/\s+/).filter(Boolean)
      .map(id => document.getElementById(id)).filter(Boolean);
    assert(descriptions.some(node => !node.hidden && node.textContent === runningWords), "Waiting Play lost the running-game reason");
    button.focus();
    assert(document.activeElement === button, "Waiting Play cannot receive keyboard focus");
  };

  await test("recovery.reopened_running_game_stays_waiting_after_held_work_is_stopped", async () => {
    const view = fixture("w13-stopped");
    view.folder = { ...view.session.start, canPlay: true };
    const calls = [];
    const bridge = { call: async (name, args) => {
      calls.push({ name, args });
      assert(name === "game_launch", "The test attempted unexpected native work");
      return { state: "running", folder: args.folder, pid: 91, startedAt: "synthetic", log: null, exit: null };
    } };
    const id = "recovery-running-play-test";
    const remove = router.register(id, { ...recovery,
      render: state => ({ ...recovery.render({ ...state, bridge, checking: true }), id }) });
    try {
      await window.gdlCheck.show({ ...view, page: id });
      control("w13-play").click();
      await settled();
      equal(store.state.game.state, "running");
      const game = copy(store.state.game);
      router.go("w1");
      const reopened = fixture("w13-held");
      reopened.folder = { ...reopened.session.start, canPlay: true };
      reopened.game = game;
      const hold = reopened.events.find(event => event.kind === "hold");
      hold.resumesWhen = "gameClosed";
      hold.error = { code: "game.running", rule: "running", args: {}, actions: ["stop"], detail: "Synthetic running game" };
      await window.gdlCheck.show({ ...reopened, page: id });
      assert(control("w13-stop"), "The rebuilt page did not reattach recovery");
      store.jobEvent(copy(view.events.find(event => event.kind === "finished")));
      await settled();
      const play = control("w13-play");
      assertWaiting(play);
      play.click();
      await settled();
      equal(calls.map(call => call.name), ["game_launch"]);
      equal(window.gdlCheck.audit().references, []);
    } finally { router.go("w1"); remove(); await window.gdlCheck.show(fixture("w1")); }
  });

  await test("problem.reopened_running_game_keeps_play_focusable_with_its_reason", async () => {
    const view = fixture("w14-newerLauncher");
    const calls = [];
    const bridge = { call: async (name, args) => {
      calls.push({ name, args });
      assert(name === "game_launch", "The test attempted unexpected native work");
      return { state: "running", folder: args.folder, pid: 92, startedAt: "synthetic", log: null, exit: null };
    } };
    const id = "problem-running-play-test";
    const remove = router.register(id, { ...folders,
      render: state => ({ ...folders.render({ ...state, bridge, checking: true }), id }) });
    try {
      await window.gdlCheck.show({ ...view, page: id });
      control("w14-error-play").click();
      await settled();
      equal(store.state.game.state, "running");
      router.go("w1");
      router.go(id);
      await settled();
      const play = control("w14-error-play");
      assertWaiting(play);
      play.click();
      await settled();
      equal(calls.map(call => call.name), ["game_launch"]);
      assert(control("w14-error-openInstalledLauncher").getAttribute("aria-disabled") !== "true",
        "A running game disabled another offered action");
      equal(window.gdlCheck.audit().references, []);
    } finally { router.go("w1"); remove(); await window.gdlCheck.show(fixture("w1")); }
  });
});
window.gdlPageTestGroups.push(async ({ test, equal, assert, taskTurn }) => {
  const [store, router, ipc] = await Promise.all([
    import(new URL("js/store.js", location.href)), import(new URL("js/router.js", location.href)),
    import(new URL("js/ipc.js", location.href)),
  ]);
  const states = await ipc.call("selfcheck_states");
  const copy = value => JSON.parse(JSON.stringify(value));
  const fixture = id => copy(states.find(view => view.id === id));
  const control = id => document.querySelector(`#gdl-root [data-focus="${id}"]`);
  const settled = taskTurn;
  const finish = outcome => {
    if (outcome === "succeeded") return fixture("w13-install-rolled-back").events.find(event => event.kind === "finished");
    const event = fixture("w13-stopped").events.find(value => value.kind === "finished");
    if (outcome === "failed") Object.assign(event, { outcome,
      error: { code: "recover.failed", rule: "failed", args: {}, actions: ["retry", "copyDetails"],
        detail: "Synthetic recovery refusal" } });
    return event;
  };
  for (const outcome of ["succeeded", "cancelled", "failed"]) {
    for (const origin of ["stop", "dialog"]) {
      await test(`recovery.${outcome}_moves_${origin}_focus_to_the_terminal_heading`, async () => {
        try {
          await window.gdlCheck.show(fixture("w13-held"));
          const stop = control("w13-stop");
          stop.focus();
          if (origin === "dialog") {
            stop.click();
            assert(document.getElementById("w13-stop-dialog")?.open, "The Stop confirmation did not open");
            assert(document.activeElement === control("w13-stop-dialog-safe"), "The dialog did not hold focus");
          } else assert(document.activeElement === stop, "Stop did not hold focus");
          store.jobEvent(finish(outcome));
          await settled();
          const heading = document.getElementById("w13-title");
          assert(document.activeElement === heading, "Completion lost focus instead of moving it to the terminal heading");
          equal(control("w13-stop"), null);
          equal(document.getElementById("w13-stop-dialog"), null);
          assert(control(outcome === "succeeded" ? "w13-continue" : outcome === "cancelled" ? "w13-retry" : "w13-error-retry"),
            "The terminal action is missing");
        } finally { await window.gdlCheck.show(fixture("w1")); }
      });
    }
  }
  await test("recovery.completion_preserves_a_surviving_focus_target", async () => {
    try {
      await window.gdlCheck.show(fixture("w13-held"));
      control("about").focus();
      store.jobEvent(finish("succeeded"));
      await settled();
      assert(document.activeElement === control("about"), "Completion stole focus from a surviving control");
    } finally { router.go("w1"); await window.gdlCheck.show(fixture("w1")); }
  });
});

/** Reads every supplied state, hidden regions included: nothing the window can show names the alpha. */
window.gdlPageTestGroups.push(async ({ test, equal, assert }) => {
  const ipc = await import(new URL("js/ipc.js", location.href));
  const states = await ipc.call("selfcheck_states");
  await test("details.no_state_shows_the_alpha", async () => {
    const shown = [];
    let inspections = 0;
    for (const view of states) {
      // Technical details, W14's inspection among them, are built hidden until their disclosure
      // opens.
      await window.gdlCheck.show(view);
      // The page's whole text, hidden regions included, since a hidden view has no layout for
      // innerText to read.
      const text = document.body.textContent;
      if (/alpha/i.test(text)) shown.push(view.id);
      if (text.includes("otherInstallerMarkers")) inspections += 1;
    }
    await window.gdlCheck.show(states.find(view => view.id === "w1"));
    equal(shown, []);
    // The folder inspections, where the alpha's names were printed, are among the text read.
    assert(inspections > 0, "No state's text held a folder's inspection");
    return `${states.length} states, ${inspections} holding an inspection`;
  });
});

/** Checks every supplied page state, including the active confirmation scroll. */
window.gdlPageTestGroups.push(async ({ test, equal, assert, taskTurn }) => {
  let states = [];
  let store;
  let router;
  let art;
  const loaded = await test("states.the_native_states_and_page_modules_are_available", async () => {
    let ipc;
    [store, router, art, ipc] = await Promise.all([
      import(new URL("js/store.js", location.href)),
      import(new URL("js/router.js", location.href)),
      import(new URL("js/art.js", location.href)),
      import(new URL("js/ipc.js", location.href)),
    ]);
    states = await ipc.call("selfcheck_states");
    assert(Array.isArray(states) && states.length > 0, "No page states were supplied");
    const ids = states.map(view => view.id);
    assert(ids.every(id => typeof id === "string" && id.length > 0), "A page state has no id");
    equal(new Set(ids).size, ids.length);
  });
  if (!loaded.passed) return;

  const sheetClasses = [...new Set(Object.values(art.SHEET))];
  for (const view of states) {
    const prefix = `states.${view.id}`;
    let audit;
    const rendered = await test(`${prefix}.the_state_is_rendered`, async () => {
      await window.gdlCheck.show(view);
      await taskTurn();
      equal(router.current()?.id, view.page.toLowerCase());
      audit = window.gdlCheck.audit();
      assert(audit && typeof audit === "object", "The rendered page supplied no audit");
    });
    const assertions = [
      ["one_h1", () => equal(audit.h1, 1)],
      ["at_most_one_selected", () => {
        assert(Number.isInteger(audit.selected) && audit.selected >= 0 && audit.selected <= 1,
          `${audit.selected} selected items were found`);
      }],
      ["every_item_has_a_name", () => equal(audit.unnamedItems, [])],
      ["names_are_distinct", () => equal(audit.duplicateNames, [])],
      ["every_reference_resolves", () => equal(audit.references, [])],
      ["the_focus_target_is_focusable", () => equal(audit.focusable, true)],
      ["words_stand_on_a_floor", () => equal(audit.wordsWithoutFloor, [])],
      ["no_floor_scrolls", () => equal(audit.scrollingFloors, [])],
      ["floors_blend_with_the_sheet", () => equal(audit.stackedFloors, [])],
      ["the_sheet_is_the_maps", () => {
        const root = document.getElementById("gdl-root");
        const main = root.querySelector("main");
        assert(main, "The page has no main sheet");
        equal(sheetClasses.filter(name => main.classList.contains(name)),
          [art.sheetFor(view.page.toLowerCase(), store.state)]);
        for (const modal of root.querySelectorAll("dialog[open]")) {
          const sheet = modal.querySelector(".gdl-dialog-scroll");
          assert(sheet, `Dialog ${modal.id} has no scroll`);
          equal(sheetClasses.filter(name => sheet.classList.contains(name)), [art.SHEET.reading]);
        }
      }],
      ["focus_goes_to_the_heading_a_dialogs_choice_or_an_ended_jobs_action", () => {
        const root = document.getElementById("gdl-root");
        const active = document.activeElement;
        const modal = [...root.querySelectorAll("dialog[open]")].at(-1);
        assert(active && root.contains(active), "Focus left the rendered page");
        const named = active.id || active.dataset.focus || active.tagName;
        if (modal) {
          assert(modal.contains(active), "Focus escaped the open confirmation");
          assert(active.matches(".is-sel"), `Focus is on ${named}, not the confirmation's safe choice`);
          return;
        }
        // Arrival marks nothing; only a job that ended while the player watched moves on to what comes next.
        const ended = router.current()?.id === "w3" && Boolean(store.state.job?.finished);
        assert(active.matches(ended ? 'h1, .gdl-item.is-sel, [data-focus="w3-continue"]' : "h1"),
          `Focus is on ${named}, not the heading${ended ? " or the ended job's next action" : ""}`);
      }],
      ["nothing_glows_without_the_pointer", () => {
        equal(audit.litGlows, []);
        equal(audit.litLinks, []);
        // The drag line answers a file held over the window, so only the drag states draw it.
        equal(audit.draglines > 0, Boolean(view.ui?.dragOver));
      }],
    ];
    for (const [name, check] of assertions) {
      await test(`${prefix}.${name}`, () => {
        assert(rendered.passed, rendered.detail);
        check();
      });
    }
  }
});

/** Records engine facilities while requiring the blend that preserves the ink floor. */
window.gdlPageTestGroups.push(async ({ test, assert }) => {
  const css = (...args) => Boolean(window.CSS?.supports?.(...args));
  const probes = [
    ["supports.has_selector", () => css("selector(:has(*))")],
    ["supports.text_wrap_balance", () => css("text-wrap", "balance")],
    ["supports.mix_blend_mode_lighten", () => css("mix-blend-mode", "lighten"), true],
    ["supports.background_clip_text", () => css("background-clip", "text")
      || css("-webkit-background-clip", "text")],
    ["secure_context", () => window.isSecureContext === true],
    ["clipboard_present", () => Boolean(navigator.clipboard)],
  ];
  for (const [name, probe, required = false] of probes) {
    await test(`engine.${name}`, () => {
      const supported = probe();
      if (required) assert(supported, `${name}: false; the ink floor requires this facility`);
      return JSON.stringify({ supported });
    });
  }
});

/** Drives the paint sampler without depending on a hidden engine's frame or timer scheduling. */
window.gdlPageTestGroups.push(async ({ test, equal, assert, rejects, taskTurn }) => {
  const [store, ipc] = await Promise.all([
    import(new URL("js/store.js", location.href)), import(new URL("js/ipc.js", location.href)),
  ]);
  const states = await ipc.call("selfcheck_states");
  const fixture = id => {
    const view = states.find(state => state.id === id);
    assert(view, `Missing measurement state ${id}`);
    return view;
  };

  async function clock(task, supported = false, brokenObserver = false) {
    const names = ["setTimeout", "clearTimeout", "setInterval", "clearInterval",
      "requestAnimationFrame", "cancelAnimationFrame", "PerformanceObserver"];
    const saved = new Map(names.map(name => [name, Object.getOwnPropertyDescriptor(window, name)]));
    const savedNow = Object.getOwnPropertyDescriptor(performance, "now");
    const timers = new Map();
    const frames = new Map();
    const observations = [];
    let now = 0;
    let serial = 0;
    const schedule = (callback, delay, repeat = false) => {
      const id = ++serial;
      timers.set(id, { callback, due: now + delay, delay, repeat });
      return id;
    };
    class Observer {
      static supportedEntryTypes = supported ? ["long-animation-frame"] : [];
      constructor(callback) { this.callback = callback; this.pending = []; this.disconnected = false; observations.push(this); }
      observe(options) {
        equal(options, { type: "long-animation-frame" });
        if (brokenObserver) throw new Error("Synthetic observer refusal");
      }
      takeRecords() { const records = this.pending; this.pending = []; return records; }
      disconnect() { this.disconnected = true; }
    }
    const replacements = {
      setTimeout: (callback, delay) => schedule(callback, delay), clearTimeout: id => timers.delete(id),
      setInterval: (callback, delay) => schedule(callback, delay, true), clearInterval: id => timers.delete(id),
      requestAnimationFrame: callback => { const id = ++serial; frames.set(id, callback); return id; },
      cancelAnimationFrame: id => frames.delete(id), PerformanceObserver: Observer,
    };
    for (const name of names) Object.defineProperty(window, name, { configurable: true, writable: true, value: replacements[name] });
    Object.defineProperty(performance, "now", { configurable: true, value: () => now });
    try {
      await task({
        observations,
        paint(time) {
          const callbacks = [...frames.values()];
          frames.clear();
          for (const callback of callbacks) callback(time);
        },
        async advance(to) {
          while (true) {
            const next = [...timers].filter(([, timer]) => timer.due <= to)
              .sort((a, b) => a[1].due - b[1].due || a[0] - b[0])[0];
            if (!next) break;
            const [id, timer] = next;
            now = timer.due;
            if (timer.repeat) timer.due += timer.delay;
            else timers.delete(id);
            timer.callback();
            await taskTurn();
          }
          now = to;
        },
        clean() {
          equal(timers.size, 0); equal(frames.size, 0);
          assert(observations.every(observer => observer.disconnected), "A performance observer remained connected");
        },
      });
    } finally {
      // Even an assertion failure must release the sampler before the next check renders a page.
      window.dispatchEvent(new Event("pagehide"));
      for (const [name, descriptor] of saved) {
        if (descriptor) Object.defineProperty(window, name, descriptor);
        else delete window[name];
      }
      if (savedNow) Object.defineProperty(performance, "now", savedNow);
      else delete performance.now;
    }
  }

  await test("measure.counts_frames_replays_progress_and_focuses_once", async () => {
    const view = fixture("w3-install");
    await window.gdlCheck.show(view);
    const beforeCalls = ipc.calls();
    const stop = document.querySelector('[data-focus="w3-stop"]');
    const heading = document.activeElement;
    const phase = store.state.job.phase;
    const samples = view.events.filter(event => event.kind === "progress" && event.unit === phase.unit);
    const events = [];
    const unsubscribe = store.subscribeJobs(event => events.push(event));
    const focus = stop.focus;
    let focuses = 0;
    stop.focus = function (...args) { focuses += 1; return focus.apply(this, args); };
    try {
      await clock(async timer => {
        const result = window.gdlCheck.measure(2);
        // Attach a failure handler before any synthetic callback can reject the run.
        const outcome = result.then(value => ({ value }), error => ({ error }));
        for (const time of [0, 10, 30, 80, 131, 231]) timer.paint(time);
        await timer.advance(999);
        equal(events.length, 9); equal(focuses, 0);
        assert(document.activeElement === heading, "Focus moved before the one-second cue");
        await timer.advance(1000);
        equal(events.length, 10); equal(focuses, 1);
        assert(document.activeElement === stop, "The Stop control did not receive focus");
        for (let index = 0; index < events.length; index += 1) equal(events[index], samples[index % samples.length]);
        assert(store.state.job.phase === phase, "Progress replay replaced the current phase");
        assert(document.querySelector('[data-focus="w3-stop"]') === stop, "Progress replay replaced Stop");
        await timer.advance(2000);
        timer.paint(2001);
        const answer = await outcome;
        assert(!answer.error, String(answer.error));
        equal(answer.value, { state: view.id, seconds: 2, frames: 6,
          p50Ms: 50, p95Ms: 1770, longestMs: 1770, over50Ms: 3, longFrames: null, litGlows: 0 });
        equal(focuses, 1); equal(ipc.calls(), beforeCalls); timer.clean();
      });
    } finally { unsubscribe(); stop.focus = focus; }
  });

  for (const id of ["w5-update-release", "w6-confirm-remove"]) {
    await test(`measure.${id}_focuses_its_selection_and_drains_long_frames`, async () => {
      await window.gdlCheck.show(fixture(id));
      const selected = document.querySelector(".is-sel");
      assert(selected, "The measured page has no selected action");
      const beforeCalls = ipc.calls();
      await clock(async timer => {
        const outcome = window.gdlCheck.measure(1).then(value => ({ value }), error => ({ error }));
        timer.paint(10); timer.paint(26);
        const observer = timer.observations[0];
        observer.callback({ getEntries: () => [{}, {}] });
        observer.pending.push({});
        await timer.advance(1000);
        timer.paint(1000);
        const answer = await outcome;
        assert(!answer.error, String(answer.error));
        equal(answer.value, { state: id, seconds: 1, frames: 3,
          p50Ms: 16, p95Ms: 974, longestMs: 974, over50Ms: 1, longFrames: 3, litGlows: 0 });
        assert(document.activeElement === selected, "Focus missed the safe selected action");
        equal(observer.pending, []); equal(ipc.calls(), beforeCalls); timer.clean();
      }, true);
    });
  }

  await test("measure.refuses_invalid_durations_and_overlapping_runs", async () => {
    await window.gdlCheck.show(fixture("w1"));
    await clock(async timer => {
      for (const seconds of [undefined, null, "1", 0, -1, 1.5, 121, NaN, Infinity]) {
        await rejects(() => window.gdlCheck.measure(seconds));
        timer.clean();
      }
      const outcome = window.gdlCheck.measure(120).then(() => null, error => error);
      await rejects(() => window.gdlCheck.measure(1));
      await window.gdlCheck.show(fixture("w1"));
      assert((await outcome)?.message.includes("replaced"), "Replacing a measured state was accepted");
      // Rendering the replacement queues its own live-region announcement at zero delay.
      await timer.advance(0);
      timer.clean();
    });
  });

  await test("measure.refuses_missing_or_invalid_frames_and_cleans_up", async () => {
    for (const times of [[], [10], [10, 9], [NaN]]) {
      await window.gdlCheck.show(fixture("w1"));
      await clock(async timer => {
        const outcome = window.gdlCheck.measure(1).then(() => null, error => error);
        for (const time of times) timer.paint(time);
        await timer.advance(2000);
        const error = await outcome;
        assert(error?.message.includes("animation-frame"), "Invalid frame evidence was accepted");
        timer.clean();
      });
    }
  });

  await test("measure.two_early_frames_cannot_hide_a_stalled_tail", async () => {
    await window.gdlCheck.show(fixture("w1"));
    await clock(async timer => {
      let completed = false;
      const outcome = window.gdlCheck.measure(20).then(value => ({ value }), error => ({ error }))
        .then(answer => { completed = true; return answer; });
      timer.paint(10); timer.paint(26);
      await timer.advance(20_000);
      equal(completed, false);
      await timer.advance(21_000);
      const answer = await outcome;
      assert(answer.error?.message.includes("animation-frame"), "A stalled frame stream reported timings");
      timer.clean();
    });
  });

  await test("measure.covers_the_initial_gap_and_the_frame_crossing_the_endpoint", async () => {
    await window.gdlCheck.show(fixture("w1"));
    await clock(async timer => {
      let completed = false;
      const outcome = window.gdlCheck.measure(1).then(value => { completed = true; return value; });
      timer.paint(900); timer.paint(916);
      await timer.advance(1000);
      equal(completed, false);
      timer.paint(1100);
      equal(await outcome, { state: "w1", seconds: 1, frames: 3,
        p50Ms: 184, p95Ms: 900, longestMs: 900, over50Ms: 2, longFrames: null, litGlows: 0 });
      timer.clean();
    });
  });

  await test("measure.requires_a_frame_after_the_focus_cue", async () => {
    await window.gdlCheck.show(fixture("w1"));
    await clock(async timer => {
      let completed = false;
      const outcome = window.gdlCheck.measure(1).then(value => { completed = true; return value; });
      timer.paint(10); timer.paint(1000);
      await timer.advance(1000);
      equal(completed, false);
      timer.paint(1016);
      equal((await outcome).longestMs, 990);
      timer.clean();
    });
  });

  await test("measure.closing_and_observer_failure_release_the_sampler", async () => {
    await window.gdlCheck.show(fixture("w1"));
    await clock(async timer => {
      const outcome = window.gdlCheck.measure(1).then(() => null, error => error);
      window.dispatchEvent(new Event("pagehide"));
      assert((await outcome)?.message.includes("closed"), "Closing the page did not cancel measurement");
      timer.clean();
    });
    await clock(async timer => {
      const outcome = window.gdlCheck.measure(1).then(() => null, error => error);
      equal((await outcome)?.message, "Synthetic observer refusal");
      timer.clean();
    }, true, true);
    await window.gdlCheck.show(fixture("w1"));
  });
});
