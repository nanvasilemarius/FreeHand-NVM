// Human-operated workbench. Nothing here runs an agent turn or silently adds text to the model's context.
"use strict";
(() => {
  const sections = [["files", "Files", "文件"], ["git", "Git", "Git"], ["terminal", "Terminal", "终端"],
    ["preview", "Web preview", "网页预览"], ["tasks", "Activity", "活动"], ["workspaces", "Workspaces", "工作空间"],
    ["usage", "Usage", "用量"], ["trash", "Trash", "废纸篓"],
    ["skills", "Skills", "技能管理"], ["appearance", "Appearance", "外观"],
    ["health", "About", "关于"], ["compaction", "Context", "上下文"], ["shortcuts", "Shortcuts", "快捷键"],
    ["logs", "Live Logs", "实时日志"]];
  const prefs = recall("freehand.appearance", { language: "en", font: "system", size: 14, density: "comfortable" });
  const shortTok = (n) => {
    const v = Number(n || 0);
    if (v >= 1e6) return `${(v / 1e6).toFixed(2)}M`;
    if (v >= 1e3) return `${(v / 1e3).toFixed(1)}k`;
    return String(Math.round(v));
  };
  // The active language may change after the startup preferences were loaded.
  const tr = (en, zh) => {
    if (window.freehandTranslate) {
      const translated = window.freehandTranslate(en);
      if (translated && translated !== en) return translated;
    }
    return document.documentElement.lang === "zh-CN" ? zh || en : en;
  };
  const label = (key) => { const s = sections.find((s) => s[0] === key); return tr(s[1], s[2]); };
  const defaultKeys = { new: "Mod+N", switcher: "Mod+K", settings: "Mod+,", sidebar: "Mod+B",
    files: "Alt+1", git: "Alt+2", terminal: "Mod+J", tasks: "Alt+4", health: "Alt+5", panel: "Mod+Alt+B" };
  let recordingKey = false;
  const syncKeys = () => {
    const keys = { ...defaultKeys, ...recall("freehand.keybindings", {}) };
    desktop?.setShortcuts?.(keys).catch(() => toast("Native shortcut settings could not be updated."));
    const hint = $("new").querySelector("kbd");
    if (hint) hint.textContent = keys.new.replace("Mod+", MOD);
  };
  let selected = "files";
  let connectionsCache = null;
  // a commit message being written outlives the Git panel being drawn again (a stage, an unstage, a refresh), one per
  // repository; it is let go once committed
  const commitDrafts = new Map();
  const filesAt = new Map();                          // the Files list's folder and options, per conversation
  // pages of the settings window (the workbench draws them there) and the settings tab each is on
  const settingsTab = { workspaces: "workspaces", usage: "usage", trash: "trash",
    skills: "skills", appearance: "appearance", health: "about", compaction: "context", context: "context", shortcuts: "shortcuts" };
  const button = (text, run, cls = "") => {
    const node = el("button", "btn " + cls, text);
    node.type = "button";
    node.addEventListener("click", guard(async () => {
      node.disabled = true;
      try { await run(); } finally { node.disabled = false; }
    }));
    return node;
  };
  const text = (value, cls = "lede") => el("p", cls, value);
  // a settings page's pieces: a heading with tools beside it, a box, a box with its unit, a value read out
  const heading = (title, ...tools) => {
    const node = el("div", "section-head"), box = el("span", "section-tools");
    box.append(...tools);
    node.append(el("h3", "", title), box);
    return node;
  };
  const textBox = (value = "", type = "text", placeholder = "") => {
    const node = el("input");
    node.type = type;
    node.value = value ?? "";
    node.placeholder = placeholder;
    node.spellcheck = false;
    return node;
  };
  const iconButton = (glyph, title, run, cls = "") => {
    const node = el("button", `icon ${cls}`.trim());
    node.type = "button";
    node.append(icon(glyph));
    node.title = title;
    node.setAttribute("aria-label", title);
    node.addEventListener("click", guard(async () => {
      node.disabled = true;
      try { await run(); } finally { node.disabled = false; }
    }));
    return node;
  };
  const unit = (node, word) => { const box = el("span", "unit"); box.append(node, word); return box; };
  const value = (words) => el("span", "value", words);
  const actions = (note, ...buttons) => {
    const box = el("div", "settings-actions");
    if (note) box.append(el("span", "note", note));
    box.append(...buttons);
    return box;
  };
  const disclosure = (title, ...content) => {
    const box = el("details", "more-settings"), summary = el("summary");
    summary.append(icon("chev"), title);
    box.append(summary, ...content);
    return box;
  };
  // a shortcut as the system writes it: ⌥⌘B on a Mac, Ctrl+Alt+B elsewhere
  const pretty = (combo) => {
    const parts = combo.split("+"), key = parts.pop();
    if (MOD !== "⌘") return [...parts.map((p) => (p === "Mod" ? "Ctrl" : p)), key].join("+");
    return ["Alt", "Shift", "Mod"].filter((m) => parts.includes(m))
      .map((m) => ({ Alt: "⌥", Shift: "⇧", Mod: "⌘" })[m]).join("") + key;
  };
  const row = (...nodes) => { const n = el("div", "wb-row"); n.append(...nodes); return n; };
  const field = (title, value = "", type = "text") => {
    const wrap = el("label", "wb-field");
    const input = el(type === "textarea" ? "textarea" : "input");
    if (type !== "textarea") input.type = type;
    input.value = value;
    input.spellcheck = false;
    wrap.append(el("span", "", title), input);
    return { wrap, input };
  };
  const select = (options, value, change) => {
    const node = el("select");
    for (const [v, name] of options) { const opt = el("option", "", name); opt.value = v; node.append(opt); }
    node.value = value;
    if (change) node.addEventListener("change", () => change(node.value));
    return node;
  };
  const request = (name, data = {}, sid = view.session) => {
    const query = new URLSearchParams({ ...(sid ? { session: sid } : {}), ...data });
    return api(`/api/workbench/${name}?${query}`);
  };
  const post = async (name, data = {}, sid = view.session) => {
    const result = await api(`/api/workbench/${name}`, { session: sid, ...data });
    // Saving stays independent of the network, whichever editor submitted the connection.
    if (name === "connection" && result.check_required) checkConnection(result.id, sid, true);
    if (name === "connection" && data.operation === "delete") connectionChecks.delete(data.id);
    return result;
  };
  const connectionChecks = new Map();
  // the saved model list a connection is being edited to: ticking a checklist row edits only this map, so the
  // page is not redrawn (focus and scroll stay) and drafts of other connections are never touched
  const modelListDrafts = new Map();
  const updateConnectionChecks = () => document.querySelectorAll("[data-connection-check]")
    .forEach((node) => node.updateCheck());
  const discoveryMessage = (error) => {
    const messages = {
      discovery_unauthorized: "认证失败（HTTP 401），请检查 API 密钥或重新登录。",
      discovery_forbidden: "访问被拒绝（HTTP 403），请检查凭据权限。",
      discovery_unsupported: "未找到模型列表接口或接口不受支持，请检查地址；仍可手动填写模型 ID。",
      discovery_timeout: "连接检查超时，可稍后重试。",
      discovery_credentials: "凭据不可用，请检查密钥变量或重新登录。",
      discovery_signin: "无法刷新登录，请检查网络或重新登录。",
      discovery_network: "无法访问服务，请检查地址、网络和 TLS 证书。",
      discovery_unknown: "无法加载模型列表，服务可能不支持此功能；仍可手动填写模型 ID。",
    };
    return tr(error.message, messages[error.code]);
  };
  const checkConnection = (id, sid, force = false) => {
    const previous = connectionChecks.get(id);
    if (previous && !force) return previous.promise;
    const check = { pending: true, models: null, error: null };
    connectionChecks.set(id, check);
    check.promise = (async () => {
      let timer;
      try {
        // Bound what the person waits for even during DNS resolution or a sign-in refresh.
        const got = await Promise.race([post("connection-models", { id }, sid), new Promise((resolve, reject) => {
          timer = setTimeout(() => reject(Object.assign(new Error("Connection check timed out. Try again later."),
            { code: "discovery_timeout" })), 5000);
        })]);
        check.models = got.models;
        check.metadata = got.metadata;
      } catch (error) { check.error = error; }
      finally {
        clearTimeout(timer);
        check.pending = false;
        // A newer save owns the status; late results from an older address or key must not repaint it.
        if (connectionChecks.get(id) === check) updateConnectionChecks();
      }
      return check;
    })();
    updateConnectionChecks();
    return check.promise;
  };
  const connectionCheckCard = (id, sid, current = () => true, changed = () => {}) => {
    const status = el("span", "connection-check-status");
    status.setAttribute("role", "status");
    const retry = button(tr("Check again", "重新检查"), () => checkConnection(id, sid, true));
    const node = card(tr("Connection check", "连接检查"), "", retry);
    node.classList.add("connection-check");
    node.dataset.connectionCheck = id;
    node.querySelector(".what").append(status);
    let rendered = null, pending;
    node.updateCheck = () => {
      node.hidden = !current();
      if (node.hidden) return;
      const check = connectionChecks.get(id);
      retry.disabled = Boolean(check?.pending);
      retry.textContent = check ? tr("Check again", "重新检查") : tr("Check connection", "检查连接");
      status.textContent = !check ? tr("Lists models using the saved address and credentials.",
        "使用已保存的地址和凭据获取模型列表。") : tr("Saved · ", "已保存 · ") + (check.pending
        ? tr("Checking connection…", "正在检查连接…") : check.error ? discoveryMessage(check.error)
          : check.models?.length ? tr(`${check.models.length} models found.`, `已获取 ${check.models.length} 个模型。`)
            : tr("No models listed; a model ID can still be entered manually.", "未返回模型，仍可手动填写模型 ID。"));
      if (active(node) && (rendered !== check || pending !== check?.pending)) {
        rendered = check; pending = check?.pending; changed(check);
      }
    };
    node.updateCheck();
    queueMicrotask(() => { if (active(node)) node.updateCheck(); });
    return node;
  };
  const danger = (title, detail, action = "Continue") => confirmDialog(title, detail, action, { danger: true });
  // Settings overlays a still-usable drawer; each surface owns its attached body independently.
  const active = (body) => body.isConnected
    && (!body.closest("dialog") || body.closest("dialog").open)
    && (!body.closest("#drawer") || !$("drawer").hidden);
  const size = (n) => n >= 1e9 ? `${(n / 1e9).toFixed(2)} GB` : fileSize(n || 0);
  const newSession = async () => { await ensureSession(); return Boolean(view.session); };
  const explainFolder = (body) => body.append(panelEmpty("folder", tr("No conversation yet", "还没有会话"), tr(
    "A conversation's files, Git and preview show here. Starting one does not call a model.",
    "会话的文件、Git 与预览会显示在这里。新建会话不会调用模型。"), button(tr("Start a conversation", "新建会话"),
    async () => { if (await newSession()) open(selected); }, "ink")));
  function feedback(path, lines = "", line = "") {
    guard(async () => {
      const quote = (line || window.getSelection()?.toString() || "").slice(0, 4000);
      const note = await askText(tr("Review feedback", "评审反馈"), tr(
        "Describe the change you want. It will be added to your draft, not sent automatically.",
        "描述需要修改的内容。反馈会加入草稿，不会自动发送给模型。"));
      if (!note) return;
      const reference = `${path}${lines ? ":" + lines : ""}`;
      putInInput(`Review: ${reference}\n${quote ? "```\n" + quote + "\n```\n" : ""}${note}`);
      keepDraft(); saveDrafts(); input.focus();
      toast(tr("Feedback added to draft", "反馈已加入草稿"));
    })();
  }
  async function editor(path = ".", line = 1, sid = view.session) {
    await post("editor", { path, line, editor: recall("freehand.editor", "code") }, sid);
  }
  async function saveAs(path, sid) {
    const name = path.split("/").pop();
    const destination = desktop?.saveAs ? await desktop.saveAs(name) : await askText("Save a copy",
      "Absolute destination path, including the new name. Existing files are never overwritten.");
    if (destination) { await post("save-as", { path, destination }, sid); toast("Copy saved"); }
  }
  // where Models is: a connection open, adding one, or one's advanced settings; forgotten when Settings opens
  const modelsView = {};
  let settingsHost = null, settingsKey = "";
  // A page of the settings window, drawn into *host*; open() of the same page later draws it there again.
  async function render(key, host, options = {}) {
    settingsHost = host; settingsKey = key;
    const body = el("div", "workbench");
    body.dataset.section = key;
    host.replaceChildren(body);
    body.append(text(tr("Loading…", "加载中…")));
    try {
      await panels[key](body, view.session, options);
    } catch (error) {
      if (active(body)) body.replaceChildren(text(error.message, "wb-error"),
        button(tr("Try again", "重试"), () => render(key, host, options)));
    }
  }
  async function open(key = selected) {
    if (key === "terminal") { window.freehandPanels?.terminal.show(); return; }
    if (settingsTab[key]) {
      if (settingsHost?.isConnected && settingsHost.closest("dialog")?.open && settingsKey === key) {
        return render(key, settingsHost);
      }
      openSettings(settingsTab[key]);                 // not awaited: it settles when the window closes
      return;
    }
    if (!sections.some((s) => s[0] === key)) return;
    selected = key;
    const sid = view.session;
    const body = el("div", "workbench");
    body.dataset.section = key;
    openDrawer("workbench", label(key), [iconButton("refresh", tr("Refresh", "刷新"), () => open(key), "refresh")],
      [body]);
    if (["files", "git", "preview"].includes(key) && !sid) { explainFolder(body); return; }
    body.append(text(tr("Loading…", "加载中…")));
    try {
      await panels[key](body, sid);
    } catch (error) {
      if (active(body)) body.replaceChildren(text(error.message, "wb-error"),
        button(tr("Try again", "重试"), () => open(key)));
    }
  }
  // Spending through the period as one rising line: what was spent by each day, each session counted whole on the
  // day it was last used (by month for all time). A shape of the spending, not an invoice.
  const money = (n) => n > 0 && n < 0.01 ? "<$0.01"
    : `$${n.toLocaleString(undefined, { minimumFractionDigits: 2, maximumFractionDigits: 2 })}`;
  function usageBuckets(found, period) {
    const byMonth = period === "year";
    const key = (t) => { const d = new Date(t * 1000);
      return byMonth ? `${d.getFullYear()}-${d.getMonth()}` : d.toDateString(); };
    const buckets = [], now = new Date();
    const name = (d) => d.toLocaleDateString(undefined, byMonth ? { month: "short" }
      : { month: "short", day: "numeric" });
    if (byMonth) {                                  // the whole year, the months still to come drawn empty
      for (let m = 0; m < 12; m++) { const d = new Date(now.getFullYear(), m, 1);
        buckets.push({ key: key(d / 1000), label: name(d), cost: 0 }); }
    } else {
      const days = period === "week" ? 7 : now.getDate();
      for (let i = days - 1; i >= 0; i--) { const d = new Date(now); d.setDate(now.getDate() - i);
        buckets.push({ key: key(d / 1000), label: name(d), cost: 0 }); }
    }
    const at = new Map(buckets.map((b) => [b.key, b]));
    for (const s of found) {
      const b = at.get(key(s.updated));
      if (b) b.cost += s.cost || 0;
    }
    let sum = 0;
    for (const b of buckets) { sum += b.cost; b.total = sum; }
    return buckets;
  }
  // a bar for each day (each month, for the year), each painted as the bars of the README's benchmark chart; the
  // hovered one says what was spent then and by then
  // How much of each plan is left, for the services that report it (/api/workbench/limits). Every service is drawn
  // the same way from the same shape; one that needs a program this machine lacks says which.
  function planLimits(items, again) {
    const box = el("div", "usage-limits");
    const until = (t) => {
      const mins = Math.max(0, Math.round((t * 1000 - Date.now()) / 60000)), d = Math.floor(mins / 1440);
      const h = Math.floor(mins % 1440 / 60), m = mins % 60;
      const span = d ? `${d}d ${h}h` : h ? `${h}h ${m}m` : `${m}m`;
      return tr(`Resets in ${span}`, `${span} 后重置`);
    };
    const name = (w) => w.minutes >= 10080 ? tr("Weekly limit", "每周限额")
      : w.minutes >= 1440 ? tr(`${Math.round(w.minutes / 1440)}-day limit`, `${Math.round(w.minutes / 1440)} 天限额`)
        : w.minutes ? tr(`${Math.round(w.minutes / 60)}h limit`, `${Math.round(w.minutes / 60)} 小时限额`)
          : tr("Limit", "限额");
    for (const item of items) {
      const group = el("div", "usage-limit-group"), head = el("div", "usage-limit-head");
      head.append(el("b", "", item.name));
      if (item.plan) head.append(el("span", "plan", item.plan));
      group.append(head);
      if (item.state === "ok") {
        for (const w of item.windows) {
          const left = Math.round(100 - w.used_percent), row = el("div", "usage-limit"), what = el("div", "what");
          what.append(el("b", "", name(w)), el("span", "", w.resets_at ? until(w.resets_at) : ""));
          const ring = el("span", "ring" + (left <= 10 ? " low" : ""));
          ring.style.setProperty("--left", String(left));
          ring.setAttribute("aria-hidden", "true");
          row.append(what, el("span", "left", tr(`${left}% left`, `剩余 ${left}%`)), ring);
          group.append(row);
        }
      } else {
        const missing = item.state === "missing", hint = el("div", "usage-limit-hint");
        hint.append(text(missing ? tr(`${item.name} reports what is left of a plan only through the ${item.source}, `
          + "which is not installed on this computer. Install it and sign in to see your limits here.",
          `${item.name} 只通过 ${item.source} 提供订阅的剩余额度，而这台电脑尚未安装。安装并登录后即可在这里查看。`)
          : item.state === "signed_out" ? tr(`The ${item.source} is installed but not signed in.`,
            `${item.source} 已安装但尚未登录。`)
            : tr(`The ${item.source} could not report your limits.`, `${item.source} 未能返回额度。`)
              + (item.detail ? ` ${item.detail}` : "")));
        const steps = el("div", "steps");
        for (const command of missing ? [item.install, item.login] : [item.login]) {
          if (command) steps.append(el("code", "", command));
        }
        if (missing && item.can_install) {
          steps.append(button(tr("Install Codex CLI…", "安装 Codex CLI…"), async () => {
            // the button only asks; what will run is spelled out, and nothing runs until the person agrees
            const yes = await confirmDialog(tr("Install the Codex CLI?", "安装 Codex CLI？"),
              tr(`Freehand will run “${item.install}” on this computer. That downloads OpenAI's Codex command-line `
                + "program from the npm registry and installs it for your user account, next to your other global "
                + "npm programs. Nothing else is changed, and Freehand does not read Codex's sign-in. Afterwards, "
                + `run “${item.login}” in a terminal to sign in. You can remove it later with `
                + "“npm uninstall -g @openai/codex”.",
              `Freehand 将在这台电脑上运行“${item.install}”：从 npm 仓库下载 OpenAI 的 Codex 命令行程序，并安装到`
                + "你的用户账号下（与其他全局 npm 程序放在一起）。不会改动其他内容，Freehand 也不会读取 Codex 的登录"
                + `信息。安装后请在终端运行“${item.login}”登录。之后可用“npm uninstall -g @openai/codex”卸载。`),
              tr("Install", "安装"));
            if (!yes) return;
            const done = await post("limits-install", { service: item.id, confirm: true });
            if (!done.ok) toast(tr("Codex CLI was not installed.", "Codex CLI 未能安装。")
              + (done.detail ? ` ${done.detail}` : ""));
            await again();
          }, "ink"));
        }
        steps.append(button(tr("Check again", "重新检查"), again));
        hint.append(steps);
        group.append(hint);
      }
      const foot = el("p", "lede fine-print", item.state === "ok"
        ? tr(`Reported by the ${item.source} for the account it is signed in to. `,
          `由 ${item.source} 按其登录的账号报告。`) : "");
      if (item.manage) {
        const link = el("a", "", tr("Manage usage ↗", "管理用量 ↗"));
        link.href = item.manage; link.target = "_blank"; link.rel = "noopener noreferrer";
        foot.append(link);
      }
      group.append(foot);
      box.append(group);
    }
    return box;
  }

  function usageChart(found, period) {
    const buckets = usageBuckets(found, period), n = buckets.length;
    const top = Math.max(...buckets.map((b) => b.cost), 0.01);
    const chart = el("div", "usage-chart");
    chart.setAttribute("role", "img");
    chart.setAttribute("aria-label", tr("Estimated cost over time", "预估费用随时间变化"));
    const plot = el("div", "plot"), hits = el("div", "hits"), tip = el("div", "usage-tip");
    const centre = (i) => (i + 0.5) / n * 100;
    const heights = buckets.map((b) => b.cost > 0 ? b.cost / top * 100 : 0);
    const show = (i) => {
      [...hits.children].forEach((slot, k) => slot.classList.toggle("on", k === i));
      const at = centre(i), { label, total } = buckets[i];
      tip.style.left = `${at}%`;
      tip.style.bottom = `calc(${heights[i]}% + 12px)`;
      tip.style.transform = `translateX(${-at}%)`;                  // the first and last stay inside the card
      tip.replaceChildren(el("span", "", label), el("b", "", money(buckets[i].cost)),
        el("span", "", tr(`${money(total)} to date`, `累计 ${money(total)}`)));
      chart.classList.add("reading");
    };
    buckets.forEach((b, i) => {
      const slot = el("div"), bar = el("div", "bar");
      if (heights[i]) { bar.style.height = `${heights[i]}%`; slot.append(bar); } else slot.classList.add("none");
      bar.style.animationDelay = `${Math.min(i * 12, 300)}ms`;
      slot.addEventListener("mouseenter", () => show(i));
      hits.append(slot);
    });
    hits.addEventListener("mouseleave", () => {
      chart.classList.remove("reading");
      for (const slot of hits.children) slot.classList.remove("on");
    });
    plot.append(hits, tip);
    const axis = el("div", "axis");
    for (const i of n > 2 ? [0, Math.floor((n - 1) / 2), n - 1] : [...buckets.keys()]) {
      const label = el("span", "", buckets[i].label);
      label.style.left = `${centre(i)}%`;
      label.style.transform = `translateX(${-centre(i)}%)`;
      axis.append(label);
    }
    chart.append(plot, axis);
    return chart;
  }
  // each model's share of the cost as a stretch of one ring, the ring itself the logo's colours all the way round
  // (yellow at the top, through orange, red, pink and violet, to blue and cyan), parted by a thin gap between
  // models; the total in its middle, a legend beside it, and pointing at either picks out both
  const SPECTRUM = ["#ffc42e", "#ff8a2a", "#ff4a4a", "#ff4d8d", "#d43dd0", "#7a4dff", "#3a78ff", "#22c3f3"];
  const hue = (t) => {
    const x = Math.min(Math.max(t, 0), 1) * (SPECTRUM.length - 1), i = Math.min(Math.floor(x), SPECTRUM.length - 2);
    const rgb = (c) => [1, 3, 5].map((k) => parseInt(c.slice(k, k + 2), 16));
    const [from, to] = [rgb(SPECTRUM[i]), rgb(SPECTRUM[i + 1])];
    return `rgb(${from.map((v, k) => Math.round(v + (to[k] - v) * (x - i))).join(" ")})`;
  };
  function modelRing(models, cost) {
    const box = el("div", "usage-models"), figure = el("div", "usage-ring"), legend = el("div", "usage-legend");
    const paint = el("div", "paint"), ranked = [...models].sort((a, b) => b[1].cost - a[1].cost);
    const middle = el("div", "middle"), centre = (big, small) => middle.replaceChildren(el("b", "", big),
      el("span", "", small));
    const whole = () => centre(money(cost), tr(`${ranked.length} model${ranked.length === 1 ? "" : "s"}`,
      `${ranked.length} 个模型`));
    // where each priced model's stretch starts and ends, as fractions of the way round
    const spans = [];
    let at = 0;
    for (const [, m] of ranked) {
      const part = cost > 0 ? m.cost / cost : 0;
      spans.push(part > 0 ? [at, at + part] : null);
      at += part;
    }
    const parts = spans.filter(Boolean).length, gap = parts > 1 ? 2.5 : 0;
    const draw = (k) => {
      const stops = [];
      spans.forEach((span, i) => {
        if (!span) return;
        const [start, end] = span.map((t) => t * 360), from = start + gap / 2, to = Math.max(end - gap / 2, from);
        const shade = (c) => k === null || k === i ? c : `color-mix(in srgb, ${c} 22%, transparent)`;
        stops.push(`transparent ${start}deg ${from}deg`);
        for (let d = from; d < to; d += 12) stops.push(`${shade(hue(d / 360))} ${d}deg`);
        stops.push(`${shade(hue(to / 360))} ${to}deg`, `transparent ${to}deg ${end}deg`);
      });
      paint.style.background = stops.length ? `conic-gradient(${stops.join(", ")})` : "var(--fill)";
    };
    // two services can offer a model of the same name: then each says which it is
    const names = ranked.map(([m]) => modelLabel(m) || "Unknown model");
    const lines = [];
    ranked.forEach(([name, m], i) => {
      const shown = modelLabel(name) || tr("Unknown model", "未知模型");
      const twin = names.filter((n) => n === shown).length > 1;
      const share = cost > 0 && m.cost > 0 ? Math.max(1, Math.round(m.cost / cost * 100)) : 0;
      const line = el("div", "usage-model"), what = el("div", "what"), dot = el("span", "dot");
      dot.style.background = spans[i] ? hue((spans[i][0] + spans[i][1]) / 2) : "var(--fill-strong)";
      what.append(el("b", "", shown), el("span", "", [twin ? name : "",
        tr(`${m.count} conversation${m.count === 1 ? "" : "s"}`, `${m.count} 个会话`)].filter(Boolean).join(" · ")));
      line.append(dot, what, el("span", "share", share ? `${share}%` : ""),
        el("span", "amount", m.cost > 0 || m.priced ? money(m.cost) : tr("No price", "无价格")));
      line.title = name || "";
      line.addEventListener("mouseenter", () => pick(i));
      legend.append(line);
      lines.push([line, share, shown]);
    });
    let picked = null;
    const pick = (k) => {
      if (k === picked) return;
      picked = k;
      box.classList.toggle("reading", k !== null);
      lines.forEach(([line], i) => line.classList.toggle("on", i === k));
      draw(k);
      if (k === null || !lines[k][1]) whole(); else centre(`${lines[k][1]}%`, lines[k][2]);
    };
    // the ring is one painted circle: which stretch the pointer is on is read from its angle
    figure.addEventListener("mousemove", (event) => {
      const r = figure.getBoundingClientRect(), x = event.clientX - r.left - r.width / 2;
      const y = event.clientY - r.top - r.height / 2, far = Math.hypot(x, y) / (r.width / 2);
      const t = ((Math.atan2(x, -y) / (2 * Math.PI)) + 1) % 1;
      const k = far > 0.72 && far <= 1 ? spans.findIndex((span) => span && t >= span[0] && t < span[1]) : -1;
      pick(k < 0 ? null : k);
    });
    box.addEventListener("mouseleave", () => pick(null));
    draw(null);
    whole();
    figure.append(paint, middle);
    box.append(figure, legend);
    return box;
  }
  const panels = {
    async files(body, sid) {
      // where the list was, per conversation: back from a file, or the tab opened again, it is there still
      let { folder, root, order, mode } = filesAt.get(sid) || { folder: ".", root: "work", order: "name", mode: "all" };
      const tree = el("div", "file-tree"), bread = el("div", "wb-breadcrumb");
      // the filter says what it is in the field itself, as a search field does
      const search = el("input", "wb-filter");
      search.type = "search";
      search.placeholder = tr("Filter this folder", "筛选当前文件夹");
      search.setAttribute("aria-label", search.placeholder);
      search.autocomplete = "off";
      search.spellcheck = false;
      let items = [];
      const select1 = (row) => {
        tree.querySelectorAll(".file-row.selected").forEach((r) => r.classList.remove("selected"));
        row.classList.add("selected");
      };
      // a row's other actions are in its menu, under the pointer, instead of a row of buttons above the list
      const rowMenu = (anchor, item, f) => {
        select1(item);
        if (f.directory) {
          popMenu(anchor, [f.name, ["Open", () => { folder = f.path; guard(load)(); }],
            ["Open in editor", () => editor(f.path, 1, sid)], "-", ["Copy path", () => copy(f.path, "path copied")]]);
        } else {
          const extra = [["Save as…", () => saveAs(f.path, sid)], ["Feedback", () => feedback(f.path)]];
          void fileMenu(anchor, sid, f.path, extra);
        }
      };
      const render = () => {
        tree.replaceChildren();
        const found = items.filter((f) => f.name.toLowerCase().includes(search.value.toLowerCase()));
        found.sort((a, b) => Number(b.directory) - Number(a.directory)
          || (order === "modified" ? b.modified - a.modified : a.name.localeCompare(b.name)));
        for (const f of found) {
          const item = el("div", "file-row");
          const name = button("", async () => {
            select1(item);
            if (f.directory) { folder = f.path; await load(); } else previewFile(sid, f.path);
          }, f.directory ? "file-name folder" : "file-name");
          name.replaceChildren(icon(f.directory ? "folder" : "file"), el("span", "", f.name));
          name.title = f.path;
          name.addEventListener("contextmenu", (event) => { event.preventDefault(); rowMenu(name, item, f); });
          const more = el("button", "icon row-more");
          more.type = "button";
          more.setAttribute("aria-label", `More for ${f.name}`);
          more.append(icon("more"));
          more.addEventListener("click", () => rowMenu(more, item, f));
          item.append(name, el("span", "sub", f.directory ? "" : size(f.bytes)), more);
          tree.append(item);
        }
        if (!found.length) {
          tree.append(text(search.value ? tr("Nothing here matches.", "没有匹配的文件。")
            : tr("This folder is empty.", "此文件夹为空。"), "lede empty"));
        }
      };
      const load = async () => {
        const data = await request("files", { root, path: folder }, sid);
        if (!active(body)) return;
        folder = data.folder;
        filesAt.set(sid, { folder, root, order, mode });
        items = data.items;
        if (mode === "changed") {
          const changes = await api(`/api/sessions/${sid}/changes`);
          const paths = new Set(changes.files.map((f) => data.root + "/" + f.path));
          items = items.filter((f) => f.directory || paths.has(f.path));
        }
        // the folder as the steps from the top one, each a way back up
        const steps = [];
        const inside = folder.startsWith(data.root) ? folder.slice(data.root.length).split("/").filter(Boolean) : [];
        const top = root === "session" ? tr("Conversation data", "会话数据") : baseName(data.root) || data.root;
        [top, ...inside].forEach((name, i) => {
          const target = [data.root, ...inside.slice(0, i)].join("/");
          if (i) steps.push(el("span", "crumb-sep", "/"));
          const step = button(name, () => { folder = target; return load(); }, "crumb");
          step.title = target;
          step.disabled = i === inside.length;
          steps.push(step);
        });
        bread.replaceChildren(...steps);
        bread.title = folder;
        render();
      };
      search.addEventListener("input", render);
      const promote = async () => {
        const destination = await askText("Move to project", "Choose a new absolute project folder. Files will be "
          + "copied or moved there. You will choose how to preserve the original files next.");
        if (!destination) return;
        const mode = await openDialog((box, done) => {
          box.append(el("h2", "", "Copy or move working files?"), text("The original conversation and its context "
            + "stay in place. Moving leaves its working folder empty and old file links may no longer work. "
            + "Shared workspaces can only be copied."), row(button("Cancel", () => done(null)),
            button("Copy (keep original)", () => done("copy")), button("Move files", () => done("move"))));
        });
        if (!mode) return;
        const done = await post("promote", { destination, move: mode === "move", confirm: true }, sid);
        await addProject(done.path);
        toast("Project ready. Start a new conversation there; the original conversation history is preserved.");
      };
      const tools = el("button", "icon");
      tools.type = "button";
      tools.title = tr("View options and actions", "显示选项与操作");
      tools.setAttribute("aria-label", tr("Folder actions", "文件夹操作"));
      tools.setAttribute("aria-haspopup", "menu");
      tools.append(icon("more"));
      const tick = (on, words) => `${on ? "✓ " : ""}${words}`;
      tools.addEventListener("click", () => popMenu(tools, [
        tr("Show", "显示"),
        [tick(root === "work" && mode === "all", tr("All files", "全部文件")), () => {
          root = "work"; mode = "all"; folder = "."; guard(load)(); }],
        [tick(root === "work" && mode === "changed", tr("Changed files", "改动的文件")), () => {
          root = "work"; mode = "changed"; folder = "."; guard(load)(); }],
        [tick(root === "session", tr("Conversation data", "会话数据")), () => {
          root = "session"; mode = "all"; folder = "."; guard(load)(); }],
        "-",
        tr("Sort by", "排序"),
        [tick(order === "name", tr("Name", "名称")), () => { order = "name"; filesAt.set(sid, { folder, root, order,
          mode }); render(); }],
        [tick(order === "modified", tr("Recently modified", "最近修改")), () => { order = "modified";
          filesAt.set(sid, { folder, root, order, mode }); render(); }],
        "-",
        [tr("Open working folder", "打开工作文件夹"), () => post("open-folder", {}, sid)],
        [tr("Open in editor", "在编辑器中打开"), () => editor(".", 1, sid)],
        [tr("Move to project…", "迁移到项目…"), guard(promote)],
      ]));
      const bar = row(bread, tools);
      bar.classList.add("files-bar");
      body.replaceChildren(bar, search, tree);
      await load();
    },
    async git(body, sid) {
      const data = await request("git", {}, sid);
      if (!active(body)) return;
      const content = el("div", "git-content"), tabs = el("div", "wb-tabs");
      const refresh = () => open("git");
      const op = async (action, extra = {}) => {
        const result = await post("git", { action, ...extra }, sid);
        if (result.output) toast(result.output.slice(-300));
        if (result.path) {
          await addProject(result.path);
          toast("Worktree created. New conversations here have an isolated working folder.");
        } else await refresh();
      };
      const remote = async (action) => {
        if (await danger(cap(action), "Use this branch's configured remote? Git credentials and hooks are used. "
          + "Pull is fast-forward only; push never force-pushes.", cap(action))) {
          let upstream = "";
          if (action === "push" && !data.upstream) {
            upstream = await askText("Set upstream", "Remote name for this branch", data.remotes[0] || "origin");
            if (!upstream) return;
          }
          await op(action, { confirm: true, upstream });
        }
      };
      const summary = el("span", "git-branch");
      summary.append(icon("gitbranch"), el("b", "", data.branch || tr("Detached HEAD", "游离 HEAD")));
      const sync = data.ahead || data.behind ? `↑${data.ahead} ↓${data.behind}`
        : data.upstream ? tr("Up to date", "已同步") : tr("No upstream", "未设置上游");
      summary.append(el("span", "git-sync", sync));
      summary.title = [data.root, data.upstream || tr("No upstream", "未设置上游")].join("\n");
      const more = iconButton("more", tr("Git actions", "Git 操作"), () => popMenu(more, [
        ...["fetch", "pull", "push"].map((action) => [tr(cap(action)), () => guard(remote)(action)]),
        [tr("Open in editor", "在编辑器中打开"), () => guard(() => editor(".", 1, sid))()],
        "-",
        [tr("Stash (including untracked)", "贮藏（含未跟踪文件）"), () => guard(op)("stash")],
        [tr("Pop stash", "恢复最近的贮藏"), () => guard(op)("stash-pop")],
      ]), "git-options");
      more.setAttribute("aria-haspopup", "menu");
      const heading = row(summary, more);
      heading.classList.add("git-heading");
      body.replaceChildren(heading, tabs, content);
      const views = {
        Changes() {
          const chosen = new Set(), list = el("div", "git-files"), patch = el("div", "git-patch diff");
          const selection = row();
          selection.hidden = true;
          selection.classList.add("git-selection");
          patch.tabIndex = 0;
          const detail = el("div", "wb-review"), selected = { path: "", staged: false };
          const show = async (file, staged) => {
            selected.path = file.path; selected.staged = staged;
            const diff = await request("git-diff", { path: file.path, staged: staged ? "1" : "0",
              untracked: file.index === "?" ? "1" : "0" }, sid);
            if (!active(body)) return;
            // coloured as the conversation's diffs are, and opened with the file rather than below the fold
            if (diff.patch) {
              const fmt = window.freehandFormatDiffAsync;
              patch.innerHTML = fmt ? await fmt(diff.patch, false) : diffHtml(diff.patch);
              if (!active(body)) return;
            } else {
              patch.innerHTML = "";
            }
            if (!diff.patch) patch.textContent = tr("No textual difference.", "没有文本差异。");
            if (diff.cut) patch.append(text(tr("Diff truncated", "差异已截断")));
            list.querySelectorAll(".wb-row").forEach((r) => r.classList.toggle("on", r.dataset.path === file.path));
            detail.replaceChildren(row(text(tr(staged ? "Staged" : "Working tree", staged ? "已暂存" : "工作目录")),
              button("Preview", () => previewFile(sid, data.root + "/" + file.path)),
              button("Feedback", () => feedback(file.path)),
              button("Editor", () => editor(data.root + "/" + file.path, 1, sid))), patch);
          };
          for (const f of data.files) {
            const check = el("input"); check.type = "checkbox"; check.setAttribute("aria-label", `Select ${f.path}`);
            check.addEventListener("change", () => {
              if (check.checked) chosen.add(f.path); else chosen.delete(f.path);
              selection.hidden = !chosen.size;
            });
            const name = button("", () => show(f, false), "file-name");
            const code = `${f.index}${f.worktree}`.trim() || "M";
            name.replaceChildren(el("span", `git-st st-${code[0] === "?" ? "U" : code[0]}`, code), el("span", "",
              f.path));
            const line = row(check, name);
            line.dataset.path = f.path;
            if (f.index !== " " && f.index !== "?") line.append(button("Staged", () => show(f, true)));
            list.append(line);
          }
          if (!data.files.length) list.append(panelEmpty("checkCircle", tr("Nothing to commit", "没有可提交的内容"),
            tr("Working tree clean", "工作区干净")));
          const message = field("Commit message");
          message.input.value = commitDrafts.get(data.root) || "";
          message.input.addEventListener("input", () => commitDrafts.set(data.root, message.input.value));
          const selectedPaths = () => {
            if (!chosen.size) throw new Error("Select files first.");
            return [...chosen];
          };
          selection.append(button("Stage selected", () => op("stage", { paths: selectedPaths() })),
            button("Unstage", () => op("unstage", { paths: selectedPaths() })),
            button("Discard unstaged…", async () => {
              const paths = selectedPaths();
              if (await danger("Discard unstaged changes?", paths.join("\n"), "Discard"))
                await op("discard", { paths, confirm: true });
            }, "danger"));
          content.replaceChildren(list, selection, detail);
          if (data.files.length) content.append(message.wrap,
            button("Commit staged", async () => {
              if (await confirmDialog("Commit staged files?", "Git hooks and signing run as configured. "
                + "Only the index is committed.", "Commit")) {
                const said = message.input.value;
                commitDrafts.delete(data.root);             // before the panel is drawn again around the commit
                try { await op("commit", { message: said }); }
                catch (err) { commitDrafts.set(data.root, said); throw err; }
              }
            }));
          if (data.files.some((f) => `${f.index}${f.worktree}`.includes("U")
            || ["AA", "DD"].includes(`${f.index}${f.worktree}`))) {
            content.append(text("Resolve conflicting files in your editor, then stage."));
          }
          if (data.files.length) show(data.files[0], false).catch(() => {});
        },
        History() {
          content.replaceChildren();
          const detail = el("pre", "git-patch");
          for (const line of data.log.split("\n").filter(Boolean)) {
            content.append(button(line, async () => {
              const found = await request("git-commit", { commit: line.split("\t")[0] }, sid);
              detail.textContent = found.patch + (found.cut ? "\n[Truncated]" : "");
            }, "commit-row"));
          }
          content.append(detail, el("h3", "", "Stashes"), el("pre", "", data.stashes.join("\n") || "No stashes"));
        },
        Branches() {
          content.replaceChildren();
          for (const branch of data.branches) content.append(row(el("code", "file-name", branch),
            button("Switch", () => op("switch", { branch })), button("Delete…", async () => {
              if (await danger("Delete branch?", "Only merged branches can be deleted here. Worktrees are kept.",
                "Delete"))
                await op("branch-delete", { branch, confirm: true });
            }), button("Merge…", async () => {
              if (await danger("Merge branch?", `Merge ${branch} into ${data.branch}?`, "Merge"))
                await op("merge", { branch });
            })));
          content.append(button("Create & switch branch…", async () => {
            const branch = await askText("New branch", "Branch name");
            if (branch) await op("branch", { branch });
          }));
        },
        Remotes() {
          content.replaceChildren(text("Git uses its own credentials. Do not put passwords in remote URLs."));
          for (const name of data.remotes) content.append(card(name, "", button("Remove…", async () => {
            if (await danger("Remove remote?", "Local branches and commits are kept.", "Remove"))
              await op("remote-remove", { name, confirm: true });
          })));
          content.append(button("Add remote…", async () => {
            const name = await askText("Remote name", "For example: origin");
            if (!name) return;
            const url = await askText("Remote URL", "HTTPS or git@host:repository; no embedded passwords.");
            if (url) await op("remote-add", { name, url, confirm: true });
          }));
        },
        Worktrees() {
          content.replaceChildren(text("Parallel conversations sharing a folder can overlap. A worktree isolates "
            + "files and the Git index while sharing repository history."));
          for (const w of data.worktrees) content.append(card(w.branch || "Detached HEAD", w.worktree,
            button("Open project", () => addProject(w.worktree)), button("Remove…", async () => {
              if (await danger("Remove worktree?", "Only a clean worktree without active conversations can be removed. "
                + "Git refuses dirty trees. The branch and history are kept.", "Remove"))
                await op("worktree-remove", { path: w.worktree, confirm: true });
            }, "danger")));
          content.append(button("New isolated worktree…", async () => {
            const branch = await askText("New worktree",
              "New branch name. The folder is managed under Freehand/worktrees.");
            if (branch) await op("worktree-add", { branch });
          }));
        },
      };
      for (const [name, draw] of Object.entries(views)) {
        const tab = button(name, () => {
          tabs.querySelectorAll("button").forEach((b) => b.classList.toggle("on", b.dataset.name === name)); draw();
        });
        tab.dataset.name = name; tabs.append(tab);
      }
      tabs.firstChild.classList.add("on"); views.Changes();
    },
    async preview(body, sid) {
      const saved = recall("freehand.previewURLs", {});
      const frame = el("iframe", "dev-preview"); frame.title = "Local development server";
      frame.setAttribute("sandbox", "allow-scripts allow-forms allow-same-origin allow-modals allow-downloads");
      frame.referrerPolicy = "no-referrer";
      const tool = iconButton;
      const address = textBox(saved[sid] || "", "text", "localhost:3000");
      address.className = "preview-address";
      address.setAttribute("aria-label", tr("Development server URL", "开发服务器地址"));
      const stage = el("div", "preview-stage");
      const problem = el("p", "preview-problem");
      // a page as wide as the panel, or as a phone is
      let phone = recall("freehand.previewPhone", false);
      const fit = () => {
        stage.classList.toggle("phone", phone);
        for (const [node, on] of [[wide, !phone], [narrow, phone]]) node.setAttribute("aria-pressed", String(on));
      };
      const load = () => {
        const typed = address.value.trim() || "localhost:3000";
        const u = new URL(/^[a-z]+:\/\//i.test(typed) ? typed : `http://${typed}`);
        if (!["http:", "https:"].includes(u.protocol) || !["127.0.0.1", "localhost"].includes(u.hostname)
          || !u.port || u.username || u.password || u.port === location.port) throw new Error("Use a different local "
            + "development port, not Freehand's own service. Example: http://localhost:3000");
        address.value = typed;
        // Cookies are host-scoped, not port-scoped. Never disclose this app's cookie to a development server.
        u.hostname = location.hostname === "localhost" ? "127.0.0.1" : "localhost";
        frame.src = u.href;
        saved[sid] = typed; keep("freehand.previewURLs", saved);
        stage.replaceChildren(frame);
        problem.textContent = tr("A blank page? The server may refuse to be framed: open it in your browser.",
          "页面空白？服务器可能禁止嵌入，请在浏览器中打开。");
      };
      const connect = () => { try { load(); } catch (error) { problem.textContent = error.message; } };
      const form = el("form", "preview-bar");
      const wide = tool("monitor", tr("As wide as the panel", "与面板同宽"), () => { phone = false;
        keep("freehand.previewPhone", false); fit(); }, "toggle");
      const narrow = tool("phone", tr("As wide as a phone", "手机宽度"), () => { phone = true;
        keep("freehand.previewPhone", true); fit(); }, "toggle");
      const devices = el("span", "preview-devices");
      devices.append(wide, narrow);
      form.append(tool("refresh", tr("Load again", "重新加载"), connect), address, devices,
        tool("external", tr("Open in your browser", "在浏览器中打开"), () => {
          connect(); if (frame.src) window.open(frame.src, "_blank", "noopener,noreferrer");
        }));
      form.addEventListener("submit", (event) => { event.preventDefault(); connect(); });
      const terminal = button(tr("Open a terminal", "打开终端"), () => window.freehandPanels?.terminal.show());
      const go = button(tr("Open", "打开"), connect, "ink");
      stage.append(panelEmpty("globe", tr("Preview a local site", "预览本地网站"), tr("Start your dev server in a "
        + "terminal, then type its address above. Only addresses on this computer open here.", "先在终端里启动开发"
        + "服务器，再在上方输入它的地址。这里只能打开本机地址。"), terminal, go));
      fit();
      body.replaceChildren(form, stage, problem);
      if (saved[sid]) connect();
    },
    async tasks(body) {
      // Cards are kept by conversation and changed in place as the list is fetched again, so a clock keeps
      // running, a button pressed keeps its state, and a card that leaves the tab folds away instead of vanishing.
      let filter = "running", first = true, items = [];
      const cards = new Map(), list = el("div", "act-list"), tabs = el("div", "wb-tabs act-tabs");
      const bar = el("div", "act-bar"), all = el("button", "btn act-all", tr("Mark all reviewed", "全部标为已查看"));
      all.type = "button";
      bar.append(tabs, all);
      body.replaceChildren(bar, list);
      const reviewedAt = (s) => (s.id in seen ? seen[s.id] : s.seen || 0);
      const unread = (s) => !s.busy && s.updated > reviewedAt(s) + 1;
      const failed = (s) => !s.busy && ["error", "failed", "interrupted"].includes(s.status);
      // failed ones wait here until looked at, as the unread do: reviewed, they leave, and All still lists them
      const tests = { running: (s) => s.busy, failed: (s) => failed(s) && unread(s), unread, all: () => true };
      const ago = (ts) => {
        const m = Math.round(Math.max(Date.now() / 1000 - ts, 0) / 60);
        return m < 1 ? tr("just now", "刚刚") : m < 60 ? tr(`${m} min ago`, `${m} 分钟前`)
          : m < 1440 ? tr(`${Math.round(m / 60)} h ago`, `${Math.round(m / 60)} 小时前`)
            : tr(`${Math.round(m / 1440)} d ago`, `${Math.round(m / 1440)} 天前`);
      };
      const clock = (since) => {
        const t = Math.max(0, Math.floor(Date.now() / 1000 - since));
        const pad = (n) => String(n).padStart(2, "0");
        return t < 60 ? `${t}s` : t < 3600 ? `${Math.floor(t / 60)}:${pad(t % 60)}`
          : `${Math.floor(t / 3600)}:${pad(Math.floor(t / 60) % 60)}:${pad(t % 60)}`;
      };
      const doingText = (d) => !d ? tr("Working in another window", "在另一个窗口中运行")
        : { thinking: tr("Working", "工作中"), writing: tr("Writing a reply", "正在写回复"),
          retrying: tr("Retrying…", "正在重试…"), compacting: tr("Compacting the context…", "正在压缩上下文…"),
          tool: tr(`Using ${d.text}…`, `正在使用 ${d.text}…`) }[d.kind] || d.text || tr("Working…", "运行中…");
      const statusText = (s) => ({ replied: tr("Done", "已完成"), error: tr("Failed", "失败"),
        failed: tr("Failed", "失败"), interrupted: tr("Interrupted", "已中断") })[s.status]
        || (s.status ? s.status.replace(/_/g, " ") : tr("Idle", "空闲"));
      const leave = (card) => {                       // fold away, then go; the list says so when it is empty
        if (card.classList.contains("leaving")) return;
        card.style.height = `${card.offsetHeight}px`;
        card.classList.add("leaving");
        requestAnimationFrame(() => { card.style.height = "0px"; });
        setTimeout(() => { card.remove(); drawEmpty(); }, 260);
      };
      const review = (ids) => {
        const before = ids.map((id) => [id, seen[id]]);
        for (const id of ids) markSeen(id);
        drawSessions();
        for (const id of ids) if (cards.get(id) && !tests[filter](items.find((s) => s.id === id) || {})) {
          leave(cards.get(id)); cards.delete(id);
        }
        drawTabs();
        toast(ids.length === 1 ? tr("Marked as reviewed", "已标为已查看")
          : tr(`${ids.length} marked as reviewed`, `已将 ${ids.length} 个标为已查看`), [tr("Undo", "撤销"), () => {
          for (const [id, at] of before) unmarkSeen(id, at);
          drawSessions();
          load().catch(() => {});
        }]);
      };
      const make = (s) => {
        const card = el("div", "act-card");
        card.tabIndex = 0;
        card.setAttribute("role", "button");
        card.dataset.id = s.id;
        const dot = el("span", "act-dot"), main = el("div", "act-main"), side = el("div", "act-side");
        const title = el("div", "act-title"), sub = el("div", "act-sub"), now = el("div", "act-now");
        const actions = el("div", "act-actions");
        main.append(title, sub, now);
        card.append(dot, main, side, actions);
        const go = () => openSession(s.id);
        card.addEventListener("click", (event) => { if (!event.target.closest("button")) go(); });
        card.addEventListener("keydown", (event) => {
          if (event.key === "Enter" && event.target === card) { event.preventDefault(); go(); }
        });
        return card;
      };
      const fill = (card, s) => {
        const [dot, main, side, actions] = card.children;
        const [title, sub, now] = main.children;
        const kind = s.busy ? "working" : failed(s) ? "failed" : unread(s) ? "unread" : "idle";
        if (card.dataset.kind !== kind) {
          card.dataset.kind = kind;
          dot.className = `act-dot ${kind}`;
          if (kind === "working") dot.style.animationDelay = `-${(Date.now() % 5200) / 1000}s`;
          actions.replaceChildren();
          if (s.busy) {
            // a small round stop, there while the row is pointed at or reached by keyboard
            const stop = el("button", "icon act-stop");
            stop.type = "button";
            stop.title = tr("Stop", "停止");
            stop.setAttribute("aria-label", tr("Stop", "停止"));
            stop.append(icon("stop"));
            stop.addEventListener("click", guard(async () => {
              stop.disabled = true;
              stop.title = tr("Stopping…", "正在停止…");
              await api(`/api/sessions/${s.id}/interrupt`, {});
            }));
            actions.append(stop);
          } else if (kind !== "idle") {
            const done = el("button", "icon act-review");
            done.type = "button";
            done.title = tr("Mark reviewed", "标为已查看");
            done.setAttribute("aria-label", done.title);
            done.append(icon("check"));
            done.addEventListener("click", () => review([s.id]));
            actions.append(done);
          }
        }
        title.textContent = s.title || tr("(no title)", "（无标题）");
        // where, with what, and how far it has got: one quiet line
        const project = s.project === "No project" ? tr("Conversation", "对话") : s.project;
        const progress = s.busy ? [s.steps ? tr(`${s.steps} steps`, `${s.steps} 步`) : "",
          s.commands ? tr(`${s.commands} commands`, `${s.commands} 条命令`) : ""] : [];
        sub.textContent = [project, s.branch, modelLabel(s.model), ...progress].filter(Boolean).join(" · ");
        if (s.busy) {
          // what the conversation's own live line says: its latest step's description, kept while the model
          // thinks between steps; a command only when its step has none, as the conversation shows it
          const d = s.doing, raw = d?.kind === "command" && !d.label;
          now.className = "act-now" + (raw ? " cmd" : "");
          now.replaceChildren(...(raw ? [icon("prompt"), el("code", "", d.text)]
            : [el("span", "shimmer", d?.label || doingText(d))]));
          now.title = raw ? d.text : d?.label || "";
          card.dataset.since = String(s.since || s.updated);
          side.replaceChildren(el("span", "act-clock", clock(Number(card.dataset.since))));
        } else {
          now.className = "act-now" + (failed(s) ? " bad" : "");
          now.title = s.summary || "";
          now.textContent = failed(s) && s.summary ? `${statusText(s)}: ${s.summary}` : statusText(s);
          side.replaceChildren(el("span", "act-ago", ago(s.updated)));
        }
      };
      const empty = () => panelEmpty("activity", { running: tr("Nothing running", "没有运行中的会话"),
        failed: tr("Nothing failed", "没有失败的会话"), unread: tr("All caught up", "都看过了"),
        all: tr("No conversations", "没有会话") }[filter], {
        running: tr("Conversations that are working appear here, with what they are doing.",
          "正在运行的会话会显示在这里，以及它们此刻在做什么。"),
        all: "" }[filter] ?? tr("Reviewed ones leave this list; All still has them.",
        "标为已查看后会离开这个列表，“全部”里仍然能找到。"));
      const drawEmpty = () => {
        const none = !list.querySelector(".act-card:not(.leaving)"), shown = list.querySelector(".act-empty");
        if (none && !shown) { const e = empty(); e.classList.add("act-empty"); list.append(e); }
        if (!none && shown) shown.remove();
        all.hidden = !(filter === "failed" || filter === "unread") || none;
      };
      const drawTabs = () => {
        for (const tab of tabs.children) {
          const n = tab.dataset.filter === "all" ? 0 : items.filter(tests[tab.dataset.filter]).length;
          tab.classList.toggle("on", tab.dataset.filter === filter);
          tab.querySelector(".count").textContent = n ? String(n) : "";
        }
      };
      const load = async () => {
        const data = await request("tasks");
        if (!active(body)) return;
        items = data.items;
        // opened with nothing running, it shows what finished since it was looked at: what its badge counted
        if (first && !items.some((s) => s.busy) && items.some(unread)) filter = "unread";
        first = false;
        const shown = items.filter(tests[filter]);
        const ids = new Set(shown.map((s) => s.id));
        for (const [id, card] of cards) if (!ids.has(id)) { leave(card); cards.delete(id); }
        let at = null;                                  // in the order of the list, new ones in their place
        for (const s of shown) {
          let card = cards.get(s.id);
          if (!card) { card = make(s); cards.set(s.id, card); card.classList.add("entering"); }
          fill(card, s);
          const next = at ? at.nextElementSibling : list.firstElementChild;
          if (next !== card) list.insertBefore(card, next);
          at = card;
        }
        drawTabs();
        drawEmpty();
      };
      for (const [key, en, zh] of [["running", "Running", "运行中"], ["failed", "Failed", "失败"],
        ["unread", "Needs review", "待查看"], ["all", "All", "全部"]]) {
        const tab = el("button", "btn", tr(en, zh));
        tab.type = "button";
        tab.dataset.filter = key;
        tab.append(el("span", "count"));
        tab.addEventListener("click", () => {
          if (filter === key) return;
          filter = key;
          for (const card of cards.values()) card.remove();
          cards.clear();
          list.replaceChildren();
          load().catch(() => {});
        });
        tabs.append(tab);
      }
      all.addEventListener("click", () => review(items.filter(tests[filter]).map((s) => s.id)));
      await load();
      if (!active(body)) return;
      let tick = 0;
      const timer = setInterval(() => {
        if (!active(body)) { clearInterval(timer); return; }
        for (const card of cards.values()) {
          const clockNode = card.querySelector(".act-clock");
          if (clockNode) clockNode.textContent = clock(Number(card.dataset.since));
        }
        if (++tick % 3 === 0) load().catch(() => {});
      }, 1000);
    },
    async workspaces(body) {
      const data = await request("workspaces");
      if (!active(body)) return;
      const total = data.items.reduce((n, w) => n + w.bytes, 0);
      body.replaceChildren(card(tr("Space used", "已用空间"), tr(`${size(data.free)} free on this disk`,
        `磁盘剩余 ${size(data.free)}`), value(size(total))), el("h3", "", tr("Folders", "目录")));
      for (const w of data.items) {
        const owners = w.owners.map((o) => o.title || o.id);
        const files = `${w.files}${w.partial ? "+" : ""} ${tr(w.files === 1 ? "file" : "files", "个文件")}`;
        const row = card(owners.length ? owners.join(", ") : tr("Not used by a conversation", "未被会话使用"),
          `${short(w.path)} · ${files}`, value(size(w.bytes)));
        row.querySelector(".what span")?.classList.add("mono");
        const live = w.owners.filter((o) => !o.trash);
        if (live.length === 1) row.append(button(tr("Open", "打开"), () => openSession(live[0].id)));
        if (!w.owners.length) row.append(button(tr("Clean up…", "清理…"), async () => {
          const confirm = await askText(tr("Permanently remove workspace", "永久删除工作空间"), tr(`Type ${w.id} to `
            + "delete these files. This cannot be undone. Export anything important first.",
          `输入 ${w.id} 以删除这些文件。此操作无法撤销，请先导出重要内容。`));
          if (confirm) { await post("cleanup", { id: w.id, confirm }); await open("workspaces"); }
        }, "danger"));
        body.append(row);
      }
      if (!data.items.length) body.append(el("div", "card empty", tr("No workspaces yet.", "还没有工作空间。")));
      body.append(text(tr("A project folder is yours and is never cleaned up here. A workspace of a conversation in "
        + "the Trash stays until that conversation is deleted for good.", "项目目录属于你，这里不会清理。废纸篓中会话"
        + "的工作空间会保留，直到该会话被永久删除。")));
    },
    async usage(body) {
      const data = await request("usage");
      if (!active(body)) return;
      let period = "week";
      // The page is about one service at a time: what a plan covered is not money spent with a key. It opens on the
      // service of the conversation in view (or the one a new conversation would use).
      // Rows that do not say their service (a server from before they did) are all shown: none can be told apart.
      const known = data.items.some((s) => s.service);
      const current = known ? (view.state || view.overview || {}).service || "" : "";
      const services = [...new Set([current, ...data.items.map((s) => s.service)].filter(Boolean))];
      let service = current, limitItems = [];
      const mine = (s) => !service || s.service === service;
      const onPlan = () => Boolean(service) && data.items.some((s) => s.service === service && s.plan);
      const PERIODS = [["week", tr("7 days", "7 天")], ["month", tr("This month", "本月")],
        ["year", tr("This year", "本年")]];
      const periods = seg(PERIODS, period, (v) => { period = v; draw(); });
      periods.setAttribute("role", "group");
      periods.setAttribute("aria-label", tr("Period", "时间范围"));
      const tokens = (n) => n >= 1e9 ? `${(n / 1e9).toFixed(1)}B` : n >= 1e6 ? `${(n / 1e6).toFixed(1)}M`
        : n >= 1e3 ? `${Math.round(n / 1e3)}K` : String(n);
      const since = (p, back = 0) => {
        const d = new Date();
        if (p === "year") d.setFullYear(d.getFullYear() - back, 0, 1);
        else if (p === "month") d.setMonth(d.getMonth() - back, 1);
        else d.setDate(d.getDate() - 7 * (back + 1));
        d.setHours(0, 0, 0, 0);
        return d.getTime() / 1000;
      };
      const result = el("div", "usage-result"), draw = () => {
        periods.querySelectorAll("button").forEach((b, i) => b.classList.toggle("on", PERIODS[i][0] === period));
        const from = since(period);
        const found = data.items.filter((s) => s.updated >= from && mine(s));
        const cost = found.reduce((n, s) => n + (s.cost || 0), 0);
        // the same stretch of the period before, so "up 30%" compares like with like
        let change = null;
        {
          const start = since(period, 1), stop = period === "week" ? from : start + (Date.now() / 1000 - from);
          const earlier = data.items.filter((s) => s.updated >= start && s.updated < stop && mine(s))
            .reduce((n, s) => n + (s.cost || 0), 0);
          if (earlier > 0) change = cost / earlier - 1;
        }

        const overview = el("div", "usage-overview"), head = el("div", "usage-head"), total = el("div", "usage-total");
        const whole = money(cost), cents = /^\$[\d,]+\.\d\d$/.test(whole) ? whole.slice(-3) : "";
        const figure = el("b", "", cents ? whole.slice(0, -3) : whole);
        if (cents) figure.append(el("small", "", cents));
        const caption = onPlan() ? { month: tr("Covered by your plan this month, at API prices",
          "本月由订阅承担（按 API 价格折算）"), week: tr("Covered by your plan in the last 7 days, at API prices",
          "最近 7 天由订阅承担（按 API 价格折算）"), year: tr("Covered by your plan this year, at API prices",
          "今年由订阅承担（按 API 价格折算）") }[period]
          : { month: tr("Spent this month", "本月花费"), week: tr("Spent in the last 7 days",
            "最近 7 天花费"), year: tr("Spent this year", "今年花费") }[period];
        total.append(el("span", "label", caption), figure);
        if (change !== null) {
          const was = { month: tr("the same days last month", "上月同期"), week: tr("the 7 days before",
            "前 7 天"), year: tr("the same days last year", "去年同期") }[period];
          const pct = `${Math.abs(Math.round(change * 100))}%`;
          total.append(el("span", "change", change >= 0
            ? tr(`↑ ${pct} on ${was}`, `较${was}上升 ${pct}`) : tr(`↓ ${pct} on ${was}`, `较${was}下降 ${pct}`)));
        }
        head.append(total, periods);
        overview.append(head);
        // nothing spent in the period: a sentence that says so, not an empty chart that looks broken
        overview.append(cost > 0 ? usageChart(found, period)
          : el("div", "usage-empty", onPlan() ? tr("Nothing used on this plan in this period.",
            "这段时间没有使用该订阅。") : tr("Nothing spent in this period.", "这段时间没有花费。")));
        const figures = el("div", "usage-figures");
        const stat = (label, n) => { const box = el("div", "usage-stat");
          box.append(el("span", "", label), el("b", "", n)); return box; };
        const totalInput = found.reduce((n, s) => n + (s.input || 0), 0);
        const totalOutput = found.reduce((n, s) => n + (s.output || 0), 0);
        const totalCached = found.reduce((n, s) => n + (s.cached || 0), 0);
        const totalWrite = found.reduce((n, s) => n + (s.cache_write || 0), 0);
        const totalSaved = found.reduce((n, s) => n + (s.cache_saved_usd || 0), 0);
        const hitRate = totalInput > 0 ? `${Math.min(100, Math.round((totalCached * 1000) / totalInput) / 10)}%` : "—";
        figures.append(stat(tr("Conversations", "会话"), found.length.toLocaleString()),
          stat(tr("Per conversation", "平均每个会话"), found.length ? money(cost / found.length) : "—"),
          stat(tr("Input tokens", "输入 tokens"), tokens(totalInput)),
          stat(tr("Output tokens", "输出 tokens"), tokens(totalOutput)),
          stat(tr("Cached reads", "缓存命中"), `${tokens(totalCached)} (${hitRate})`),
          stat(tr("Cache writes", "缓存写入"), tokens(totalWrite)),
          stat(tr("Cache savings", "缓存节省"), totalSaved > 0 ? money(totalSaved) : "—"));
        overview.append(figures);
        result.replaceChildren(overview);

        const models = new Map();
        for (const s of found) {
          const m = models.get(s.model) || { cost: 0, priced: false, count: 0 };
          m.cost += s.cost || 0; m.count += 1; m.priced = m.priced || s.cost_known !== false;
          models.set(s.model, m);
        }
        if (models.size) {
          result.append(el("h3", "", tr("By model", "按模型")), modelRing(models, cost));
          if (found.some((s) => s.cost_known === false)) {
            result.append(text(tr("Some models have no known price, so the totals leave them out.",
              "部分模型没有已知价格，总计未包含它们。")));
          }
        }

        // Local Energy & Bill-Based Electricity Cost Estimator (never assumes static $/kWh or grid-only power).
        const ENERGY_KEY = "freehand.energy_prefs.v1";
        let ep = {
          mode: "self_producer",
          currency: "RON",
          gridSharePct: 0,
          storageKwh: 128,
          avgWatts: 120,
          avgTokPerSec: 35,
          bills: [{ amt: "", kwh: "" }, { amt: "", kwh: "" }, { amt: "", kwh: "" }, { amt: "", kwh: "" }, { amt: "", kwh: "" }],
        };
        try {
          const raw = localStorage.getItem(ENERGY_KEY);
          if (raw) {
            const parsed = JSON.parse(raw);
            if (parsed && typeof parsed === "object") ep = { ...ep, ...parsed };
            if (!Array.isArray(ep.bills) || ep.bills.length !== 5) {
              ep.bills = Array.from({ length: 5 }, (_, i) => (parsed?.bills?.[i] || { amt: "", kwh: "" }));
            }
          }
        } catch {}
        const saveEp = () => { try { localStorage.setItem(ENERGY_KEY, JSON.stringify(ep)); } catch {} };

        const energyCard = el("div", "energy-card");
        const eHead = el("div", "energy-head");
        eHead.append(el("h3", "", tr("Local energy & electricity cost estimator", "本地能耗与电费估算器")));
        const eSummary = el("div", "energy-summary");
        const recalcEnergy = () => {
          let sumAmt = 0, sumKwh = 0, validBills = 0;
          for (const b of ep.bills) {
            const a = Number(b.amt);
            const k = Number(b.kwh);
            if (a > 0 && k > 0) { sumAmt += a; sumKwh += k; validBills += 1; }
          }
          const effRate = sumKwh > 0 ? (sumAmt / sumKwh) : 0;
          const tps = Math.max(1, Number(ep.avgTokPerSec) || 35);
          const watts = Math.max(5, Number(ep.avgWatts) || 120);
          // Prefill typically runs ~4-6x faster than decode; count only non-cached input tokens + output tokens.
          const uncachedIn = Math.max(0, totalInput - totalCached);
          const activeSec = (totalOutput / tps) + (uncachedIn / (tps * 5));
          const estKwh = (activeSec / 3600) * (watts / 1000);
          const share = Math.max(0, Math.min(100, Number(ep.gridSharePct) || 0)) / 100;
          const gridCost = estKwh * share * effRate;
          const mkStat = (lbl, val) => {
            const b = el("div", "usage-stat");
            b.append(el("span", "", lbl), el("b", "", val));
            return b;
          };
          const rateText = validBills > 0
            ? `${effRate.toFixed(3)} ${ep.currency}/kWh (${validBills}/5)`
            : tr("Enter 1–5 bills", "输入 1–5 期账单");
          const costText = share === 0
            ? `0.00 ${ep.currency} (${tr("Self-produced (0% grid import)", "自发电（0% 电网购电）")})`
            : (validBills > 0 ? `${gridCost.toFixed(3)} ${ep.currency}` : `— ${ep.currency}`);
          eSummary.replaceChildren(
            mkStat(tr("Effective tariff", "实际平均电价"), rateText),
            mkStat(tr("Estimated inference energy", "估算推理耗电"), `${estKwh.toFixed(4)} kWh`),
            mkStat(tr("Estimated grid cost", "估算电网电费"), costText),
          );
        };

        const modeSel = select([
          ["self_producer", tr("Self-Producer (Solar / Battery)", "自发电（光伏 / 储能电池）")],
          ["grid_bills", tr("Grid Tariff (Latest 1–5 bills)", "电网电价（近 1–5 期账单）")],
        ], ep.mode, (v) => {
          ep.mode = v;
          if (v === "self_producer" && Number(ep.gridSharePct) === 100) { ep.gridSharePct = 0; shareInp.value = "0"; }
          if (v === "grid_bills" && Number(ep.gridSharePct) === 0) { ep.gridSharePct = 100; shareInp.value = "100"; }
          saveEp(); recalcEnergy();
        });
        const curSel = select(
          ["RON", "EUR", "USD", "GBP", "PLN", "SEK", "JPY", "INR", "IDR", "AED", "CNY"].map((c) => [c, c]),
          ep.currency, (v) => { ep.currency = v; saveEp(); recalcEnergy(); },
        );
        const mkField = (lbl, ctrl) => {
          const w = el("label", "rg-field");
          w.append(el("span", "", lbl), ctrl);
          return w;
        };
        const shareInp = textBox(String(ep.gridSharePct), "number", "0..100");
        shareInp.min = "0"; shareInp.max = "100"; shareInp.step = "5";
        shareInp.addEventListener("input", () => { ep.gridSharePct = Number(shareInp.value || 0); saveEp(); recalcEnergy(); });
        const storageInp = textBox(String(ep.storageKwh), "number", "128");
        storageInp.min = "0"; storageInp.max = "10000"; storageInp.step = "1";
        storageInp.addEventListener("input", () => { ep.storageKwh = Number(storageInp.value || 0); saveEp(); });
        const wattsInp = textBox(String(ep.avgWatts), "number", "120");
        wattsInp.min = "5"; wattsInp.max = "2000"; wattsInp.step = "5";
        wattsInp.addEventListener("input", () => { ep.avgWatts = Number(wattsInp.value || 120); saveEp(); recalcEnergy(); });
        const tpsInp = textBox(String(ep.avgTokPerSec), "number", "35");
        tpsInp.min = "1"; tpsInp.max = "1000"; tpsInp.step = "1";
        tpsInp.addEventListener("input", () => { ep.avgTokPerSec = Number(tpsInp.value || 35); saveEp(); recalcEnergy(); });

        const eGrid = el("div", "energy-grid");
        eGrid.append(
          mkField(tr("Power source", "电源模式"), modeSel),
          mkField(tr("Currency", "货币"), curSel),
          mkField(tr("Grid import share (%)", "电网购电比例 (%)"), shareInp),
          mkField(tr("Battery storage (kWh)", "储能容量 (kWh)"), storageInp),
          mkField(tr("Avg inference load (W)", "平均推理功耗 (W)"), wattsInp),
          mkField(tr("Avg speed (tok/s)", "平均速度 (tok/s)"), tpsInp),
        );

        const billsBox = el("div", "energy-bills");
        for (let i = 0; i < 5; i += 1) {
          const row = el("div", "energy-bill-row");
          const idxLbl = el("span", "energy-bill-idx", `#${i + 1}`);
          const aInp = textBox(String(ep.bills[i]?.amt ?? ""), "number", `${ep.currency}`);
          aInp.min = "0"; aInp.step = "0.01";
          const kInp = textBox(String(ep.bills[i]?.kwh ?? ""), "number", "kWh");
          kInp.min = "0"; kInp.step = "0.1";
          aInp.addEventListener("input", () => { ep.bills[i] = { ...ep.bills[i], amt: aInp.value }; saveEp(); recalcEnergy(); });
          kInp.addEventListener("input", () => { ep.bills[i] = { ...ep.bills[i], kwh: kInp.value }; saveEp(); recalcEnergy(); });
          row.append(idxLbl, aInp, kInp);
          billsBox.append(row);
        }
        const billsDetails = disclosure(tr("Latest 1–5 electricity bills (Amount & kWh)", "最近 1–5 期电费账单（金额与 kWh）"), billsBox);
        recalcEnergy();
        energyCard.append(
          eHead,
          eSummary,
          eGrid,
          billsDetails,
          el("div", "energy-note", tr(
            "Rough estimate only — actual household consumption fluctuates every hour/day depending on appliances, solar output, and battery state. Use a smart plug or inverter telemetry for exact metering.",
            "仅为粗略估算——实际家庭用电会随家电、光照与储能状态按小时/天波动。如需精确计量请以智能插座或逆变器遥测为准。",
          )),
        );
        result.append(energyCard);
      };
      // asked apart from the totals: a service may take seconds to answer, and the page should not wait for it
      const limitsBox = el("div", "usage-limits-slot");
      const drawLimits = () => {
        const shown = limitItems.filter((item) => !service || item.service === service);
        limitsBox.replaceChildren(...(shown.length ? [el("h3", "", tr("Plan limits", "订阅额度")),
          planLimits(shown, () => loadLimits(true))] : []));
      };
      const loadLimits = async (fresh) => {
        const found = await request("limits", fresh ? { fresh: 1 } : {}).catch(() => ({ items: [] }));
        if (!active(body)) return;
        limitItems = found.items;
        drawLimits();
      };
      loadLimits(false);
      const syncedLabel = el("span", "note", data.synced_at
        ? `${tr("Last synced", "上次同步")}: ${new Date(data.synced_at * 1000).toLocaleTimeString()}` : "");
      const syncBtn = button(tr("Sync now", "立即同步"), async () => {
        const fresh = await request("usage");
        if (!active(body)) return;
        data.items = fresh.items || [];
        data.synced_at = fresh.synced_at || Date.now() / 1000;
        syncedLabel.textContent = `${tr("Last synced", "上次同步")}: ${new Date(data.synced_at * 1000).toLocaleTimeString()}`;
        await loadLimits(true);
        draw();
        toast(tr("Usage synced", "用量已同步"));
      }, "quiet-btn");
      const toolbar = el("div", "usage-toolbar");
      const filter = el("label", "usage-filter");
      filter.append(el("span", "", tr("Service", "服务")), select([["", tr("All services", "全部服务")],
        ...services.map((name) => [name, name])], service, (value) => { service = value; drawLimits(); draw(); }));
      filter.hidden = !services.length;
      toolbar.append(filter, syncedLabel, syncBtn);
      body.replaceChildren(toolbar, limitsBox, result,
        text(data.note, "lede fine-print"),
        text(tr("A conversation counts in the period it was last used in, whole; this is not an invoice. Not every "
          + "service reports its quota, and none is made up here.", "会话按最后使用时间整体计入；这不是账单。并非所有服务"
          + "都会报告额度，这里不会编造。"), "lede fine-print"));
      draw();
    },
    async trash(body) {
      const data = await request("trash");
      if (!active(body)) return;
      body.replaceChildren();
      for (const s of data.items) {
        const forget = button(tr("Delete…", "删除…"), async () => {
          if (!await danger(tr("Delete for good?", "永久删除？"), tr(`“${s.title || s.id}” and its history cannot `
            + "be brought back. The files it changed stay as they are.", `“${s.title || s.id}”及其记录将无法恢复。`
            + "它改动过的文件保持不变。"), tr("Delete", "删除"))) return;
          await post("purge", { id: s.id, confirm: s.id }); await open("trash");
        }, "danger");
        forget.title = tr("Delete permanently", "永久删除");
        body.append(card(s.title || s.id, s.cwd ? short(s.cwd) : tr("No project", "无项目"),
          button(tr("Restore", "恢复"), async () => {
            const done = await post("restore", { id: s.id }); await loadOverview(); await openSession(done.id);
          }), forget));
      }
      if (!data.items.length) body.append(el("div", "card empty", tr("Trash is empty.", "废纸篓是空的。")));
      body.append(text(tr("Restoring brings back the history, attachments and snapshots. Deleting for good does not "
        + "touch the files a conversation changed.", "恢复会带回记录、附件与快照。永久删除不会改动会话改过的文件。")));
    },
    async compaction(body) {
      const data = await request("advanced");
      if (!active(body)) return;
      const sid = view.session;
      let defaults = data.values.compaction || {};
      let scope = sid ? "current" : "defaults";
      let liveWindowTokens = Number(view.state?.context_window || data.values?.context_window || 32768) || 32768;
      let liveEffectiveCapPct = Number(data.values?.effective_context_pct || 100) || 100;
      let syncedBudget = Number(data.values?.prebuffer_budget_tokens || 0) || 0;
      let latestCalibration = null;
      const budgetSelectRefs = new Set();
      const persistBudget = async (val) => {
        const clean = Math.max(0, Math.min(2000000, Math.round(Number(val) || 0)));
        syncedBudget = clean;
        for (const sel of budgetSelectRefs) {
          if (sel?.isConnected) sel.value = String(clean);
        }
        await post("context-defaults", {
          key: "prebuffer_budget_tokens", value: clean, session: sid || undefined,
        });
        window.freehandContextPopover?.refresh(true);
      };
      const settingGuide = (title, how, range, influences, expect) => {
        const det = el("details", "setting-info-details");
        det.append(el("summary", "", title));
        const g = el("div", "setting-info-grid");
        const add = (k, v) => { g.append(el("span", "setting-info-k", k), el("span", "setting-info-v", v)); };
        add(tr("How it works", "工作原理"), how);
        add(tr("Range & Recommended", "范围与建议"), range);
        add(tr("Influences", "影响范围"), influences);
        add(tr("What to expect", "预期效果"), expect);
        det.append(g);
        return det;
      };
      const breakdownSlot = el("div", "context-breakdown-slot");
      const resourceSlot = el("div", "rg-slot");
      const renderResourceCard = async () => {
        if (!active(body)) return;
        try {
          const res = await request("resource-status", {}, sid || undefined);
          if (!active(body)) return;
          const st = res.status || {};
          const cfg = res.config || {};
          let enabledRg = cfg.resource_guard !== false;
          let toastEnabledRg = cfg.resource_toast_enabled !== false;
          const toastMaxInit = Math.max(1, Math.min(100, Number(cfg.resource_toast_max_count || 1)));
          let toastWindowRg = ["second", "minute", "hour", "8hours"].includes(String(cfg.resource_toast_window || "hour"))
            ? String(cfg.resource_toast_window || "hour") : "hour";
          window.freehandSetResourceToastPrefs?.({
            enabled: toastEnabledRg, maxCount: toastMaxInit, window: toastWindowRg,
          });
          const verdict = String(st.verdict || "ok");
          const badgeCls = verdict === "critical_stop" ? "rg-crit" : verdict === "warn" ? "rg-warn" : "rg-ok";
          const badgeTxt = verdict === "critical_stop" ? "CRITICAL" : verdict === "warn" ? "WARN" : "OK";

          const barRow = (lbl, pct, sub) => {
            const r = el("div", "rg-bar-row");
            const top = el("div", "rg-bar-top");
            top.append(el("span", "rg-bar-lbl", lbl), el("span", "rg-bar-val", `${pct ?? 0}% · ${sub}`));
            const track = el("div", "rg-bar-track");
            const fill = el("div", `rg-bar-fill${pct >= 95 ? " crit" : pct >= 85 ? " warn" : ""}`);
            fill.style.width = `${Math.min(100, Math.max(0, Number(pct || 0)))}%`;
            track.append(fill);
            r.append(top, track);
            return r;
          };

          const bars = el("div", "rg-bars");
          bars.append(
            barRow("RAM", st.ram_pct, `${Math.round(st.ram_used_mb || 0)} / ${Math.round(st.ram_total_mb || 0)} MB (auto ${st.eff_ram_warn_pct ?? 85}% / ${st.eff_ram_critical_pct ?? 95}%)`),
            ...(Number(st.vram_total_mb || 0) > 0
              ? [barRow("GPU VRAM", st.vram_pct, `${Math.round(st.vram_used_mb || 0)} / ${Math.round(st.vram_total_mb || 0)} MB (auto ${st.eff_vram_warn_pct ?? 90}% / ${st.eff_vram_critical_pct ?? 99}%)`)]
              : []),
            barRow(tr("Pagefile Commit", "页面文件提交"), st.commit_pct, `${Math.round(st.commit_used_mb || 0)} / ${Math.round(st.commit_total_mb || 0)} MB`),
          );

          const mkNum = (lbl, cur, autoVal, minV, maxV) => {
            const w = el("label", "rg-field");
            w.append(el("span", "", lbl));
            const inp = textBox(cur ? String(cur) : "", "number", `Auto (${autoVal})`);
            inp.min = String(minV);
            inp.max = String(maxV);
            inp.step = maxV > 20 ? "0.5" : "1";
            w.append(inp);
            return { wrap: w, input: inp };
          };
          const fRamW = mkNum(tr("RAM Warn %", "RAM 警告 %"), cfg.resource_warn_pct, `${st.eff_ram_warn_pct ?? 85}%`, 50, 96);
          const fRamC = mkNum(tr("RAM Stop %", "RAM 强制停止 %"), cfg.resource_critical_pct, `${st.eff_ram_critical_pct ?? 95}%`, 55, 99.5);
          const fVramW = mkNum(tr("VRAM Warn %", "VRAM 警告 %"), cfg.resource_vram_warn_pct, `${st.eff_vram_warn_pct ?? 90}%`, 50, 96);
          const fVramC = mkNum(tr("VRAM Stop %", "VRAM 强制停止 %"), cfg.resource_vram_critical_pct, `${st.eff_vram_critical_pct ?? 99}%`, 55, 99.5);
          const fDeb = mkNum(tr("Debounce ticks", "防抖周期"), cfg.resource_debounce_ticks, `${st.eff_debounce_ticks ?? 3}`, 1, 15);

          const grid = el("div", "rg-inputs");
          grid.append(fRamW.wrap, fRamC.wrap, fVramW.wrap, fVramC.wrap, fDeb.wrap);

          const fToastMax = mkNum(tr("Max warning popups", "最多警告弹窗次数"), toastMaxInit, "1", 1, 100);
          fToastMax.input.value = String(toastMaxInit);
          const fToastWinWrap = el("label", "rg-field");
          fToastWinWrap.append(el("span", "", tr("Popup frequency window", "弹窗频率周期")));
          const fToastWin = select([
            ["second", tr("Per second", "每秒")],
            ["minute", tr("Per minute", "每分钟")],
            ["hour", tr("Per hour", "每小时")],
            ["8hours", tr("Per 8 hours", "每 8 小时")],
          ], toastWindowRg, (v) => { toastWindowRg = v; });
          fToastWin.setAttribute("aria-label", tr("Popup frequency window", "弹窗频率周期"));
          fToastWinWrap.append(fToastWin);
          const toastGrid = el("div", "rg-toast-controls");
          toastGrid.append(fToastMax.wrap, fToastWinWrap);

          const saveRg = button(tr("Save", "保存"), async () => {
            const toastMaxVal = Math.max(1, Math.min(100, Math.round(Number(fToastMax.input.value) || 1)));
            let ramW = fRamW.input.value.trim() ? Number(fRamW.input.value) : 0;
            let ramC = fRamC.input.value.trim() ? Number(fRamC.input.value) : 0;
            let vramW = fVramW.input.value.trim() ? Number(fVramW.input.value) : 0;
            let vramC = fVramC.input.value.trim() ? Number(fVramC.input.value) : 0;
            if (ramW > 0 && ramC > 0 && ramW >= ramC) {
              ramC = Math.min(99.5, Math.round((ramW + 1) * 10) / 10);
              toast(tr("Safeguard: RAM Stop % raised above RAM Warn %.", "安全保护：已将 RAM 停止 % 调高至高于警告 %。"));
            }
            if (vramW > 0 && vramC > 0 && vramW >= vramC) {
              vramC = Math.min(99.5, Math.round((vramW + 1) * 10) / 10);
              toast(tr("Safeguard: VRAM Stop % raised above VRAM Warn %.", "安全保护：已将 VRAM 停止 % 调高至高于警告 %。"));
            }
            await post("resource-config", {
              resource_guard: enabledRg,
              resource_warn_pct: ramW,
              resource_critical_pct: ramC,
              resource_vram_warn_pct: vramW,
              resource_vram_critical_pct: vramC,
              resource_debounce_ticks: fDeb.input.value.trim() ? Number(fDeb.input.value) : 0,
              resource_toast_enabled: toastEnabledRg,
              resource_toast_max_count: toastMaxVal,
              resource_toast_window: toastWindowRg,
            }, sid || undefined);
            window.freehandSetResourceToastPrefs?.({
              enabled: toastEnabledRg, maxCount: toastMaxVal, window: toastWindowRg,
            });
            toast(tr("System Resource Guard", "系统资源保护") + " · " + tr("Save", "保存"));
            renderResourceCard();
          }, "ink");
          const resetRg = button(tr("Reset to Auto", "重置为自动"), async () => {
            await post("resource-config", {
              resource_guard: true,
              resource_warn_pct: 0, resource_critical_pct: 0,
              resource_vram_warn_pct: 0, resource_vram_critical_pct: 0,
              resource_debounce_ticks: 0,
              resource_toast_enabled: true,
              resource_toast_max_count: 1,
              resource_toast_window: "hour",
            }, sid || undefined);
            window.freehandSetResourceToastPrefs?.({ enabled: true, maxCount: 1, window: "hour" });
            toast(tr("Reset to Auto", "重置为自动"));
            renderResourceCard();
          });
          const refreshRg = button(tr("Refresh", "刷新"), () => renderResourceCard(), "quiet-btn");

          const hdr = el("div", "rg-head");
          const leftH = el("div", "rg-head-left");
          leftH.append(
            el("h3", "", tr("System Resource Guard", "系统资源保护")),
            el("span", "ctx-badge native", `Auto · ${st.hardware_profile || "Adaptive"}`),
            el("span", `rg-badge ${badgeCls}`, badgeTxt),
          );
          hdr.append(leftH, refreshRg);

          const box = el("div", "rg-card");
          box.append(
            hdr,
            bars,
            card(
              tr("Enable Resource Guard", "启用资源保护"),
              tr("C99 hardware-adaptive RAM/VRAM/Commit protection with sustained debounce and Windows Job limits (leave blank for Auto).",
                "C99 硬件自适应 RAM/VRAM/提交内存保护，带持续防抖与 Windows 作业限制（留空即自动）。"),
              toggle(enabledRg, (on) => { enabledRg = on; }, tr("Enable Resource Guard", "启用资源保护")),
            ),
            grid,
            settingGuide(
              tr("Resource Guard guide & safeguards", "资源保护说明与安全边界"),
              tr("Samples host RAM, GPU VRAM, and OS Commit every ~1s in C99 with dual 128-bit BSS canaries. Stops runaway turns only after sustained critical ticks.",
                "通过 C99 每秒采样主机 RAM、GPU VRAM 与系统提交内存（含双 128 位 BSS 金丝雀），仅在连续达到危急周期后中止失控轮次。"),
              tr("Warn: 50%–96% · Stop: 55%–99.5% (always > Warn) · Debounce: 1–15 ticks · Recommended: leave blank (Auto).",
                "警告：50%–96% · 停止：55%–99.5%（始终大于警告）· 防抖：1–15 周期 · 推荐：留空（自动）。"),
              tr("C99 Resource Guard watchdog, Windows Job memory ceiling, Live Logs telemetry, and floating warning popups.",
                "C99 资源保护看门狗、Windows 作业内存上限、实时日志遥测与浮动警告弹窗。"),
              tr("Prevents Windows/WDDM freezes and OOM crashes while allowing brief model loading spikes via debounce.",
                "防止系统/WDDM 卡死与内存溢出崩溃，同时通过防抖容忍模型加载时的短暂峰值。"),
            ),
            card(
              tr("Resource warning popups", "资源警告弹窗"),
              tr("Show floating warning popups when RAM/VRAM reaches warning level (Live Logs always record every sample).",
                "当 RAM/VRAM 达到警告水位时显示浮动警告弹窗（实时日志始终记录每次采样）。"),
              toggle(toastEnabledRg, (on) => { toastEnabledRg = on; }, tr("Resource warning popups", "资源警告弹窗")),
            ),
            toastGrid,
            actions("", resetRg, saveRg),
          );
          resourceSlot.replaceChildren(box);
        } catch (err) {
          if (active(body)) resourceSlot.replaceChildren(text(err?.message || "Resource guard unavailable", "wb-error"));
        }
      };
      const buildCalibBanner = (bd) => {
        const cal = bd?.calibration || latestCalibration;
        if (!cal) return null;
        latestCalibration = cal;
        const win = Number(bd?.window_tokens || liveWindowTokens || 32768);
        const box = el("div", "calib-banner");
        const head = el("div", "calib-head");
        const title = el("div", "calib-title");
        title.append(
          el("span", "", tr("Auto-Calibration & Safeguards", "自动校准与安全保护")),
          el("span", "ctx-badge native", `C99 ABI v${cal.abi_version || bd?.core_abi_version || 9}`),
        );
        const applyAutoBtn = button(tr("Auto-Calibrate with Safeguards", "一键安全自动校准"), guard(async () => {
          const res = await post("auto-calibrate-context", {
            session: sid || undefined,
            window_tokens: liveWindowTokens,
            prebuffer_budget_tokens: syncedBudget,
            apply: true,
          });
          if (res?.applied?.compaction) {
            defaults = res.applied.compaction;
            if (sid && view.state) view.state.compaction = res.applied.compaction;
          }
          latestCalibration = res?.calibration || latestCalibration;
          window.freehandContextPopover?.refresh(true);
          toast(tr("Applied C99 safeguarded auto-calibration across Context, Spider, Resource Guard, and Summary.",
            "已将 C99 安全自动校准应用到上下文、蛛网、资源保护与滚动摘要。"));
          draw();
          renderBreakdown();
          renderResourceCard();
        }), "ink");
        head.append(title, applyAutoBtn);
        const meta = el("div", "calib-meta");
        meta.append(
          el("span", "", `${tr("Hardware safe window", "硬件安全窗口")}: ${shortTok(cal.hardware_safe_window_tokens || 32768)}`),
          el("span", "", `${tr("Effective cap", "有效上限")}: ${cal.recommended_effective_cap_pct || 50}% (${shortTok(cal.effective_window_tokens || 0)})`),
          el("span", "", `L1: ${shortTok(cal.synced_l1_budget_tokens || 0)}`),
          el("span", "", `${tr("Headroom", "预留空间")}: ${shortTok(cal.synced_reserve_tokens || 0)}`),
          el("span", "", `${tr("Keep recent", "保留最近")}: ${shortTok(cal.synced_keep_recent_tokens || 0)}`),
        );
        box.append(head, meta);
        const sg = Array.isArray(cal.safeguards) ? cal.safeguards : [];
        if (sg.includes("vram_window_oversized")) {
          const wEl = el("div", "calib-warn",
            `⚠ ${tr("Server context window exceeds your GPU/RAM safe ceiling and may trigger heavy SSD paging.", "服务端上下文窗口超出本机显存/内存安全上限，可能引发严重磁盘分页降速。")} (${shortTok(win)} > 2× ${shortTok(cal.hardware_safe_window_tokens || 32768)})`);
          box.append(wEl);
        }
        return box;
      };
      const renderBreakdown = async () => {
        budgetSelectRefs.clear();
        if (!sid) {
          try {
            const pre = await request("context-preview", view.next?.model ? { model: view.next.model } : {});
            if (!active(body)) return;
            const bd = pre.breakdown || {};
            if (Number(bd.window_tokens) > 0) liveWindowTokens = Number(bd.window_tokens);
            liveEffectiveCapPct = Number(bd.effective_cap_pct || 100) || 100;
            syncedBudget = Number(bd.prebuffer_budget_tokens || 0) || 0;
            latestCalibration = bd.calibration || latestCalibration;
            const vc = bd.vctx || {};
            const hlth = vc.health || {};
            const fio = bd.flash_io || vc.flash_io || {};
            const fioLast = fio.last_batch || {};
            const fioWr = fio.write_stats || {};
            const prof = bd.c99_profiler || {};
            const win = Number(bd.window_tokens) || 0;
            const used = Number(bd.used_tokens) || 0;
            const pct = Number(bd.used_percent) || 0;
            const summary = el("div", "ctx-grid");
            const stat = (lbl, val, tip = "") => {
              const box = el("div", "ctx-stat");
              if (tip) box.title = tip;
              box.append(el("span", "", lbl), el("b", "", val));
              return box;
            };
            const fioDetail = fioLast.total_requests
              ? `${fioLast.wave_count || 0}w/${fioLast.extent_count || 0}ext (${fioLast.coalesced_requests || 0} merged) · WRR ${fioLast.high_priority_count || 0}H/${fioLast.low_priority_count || 0}L · ${fioWr.append_payloads || 0}w-op · ${fioLast.fault_count || 0} faults`
              : `${fioWr.append_payloads || 0} batched appends (${((fioWr.append_bytes_written || 0) / 1024).toFixed(1)} KB) · 4 KiB WRR · Hardware-Agnostic L3`;
            const profSubTip = (prof.subsystems || [])
              .filter((s) => s.calls > 0)
              .map((s) => `${s.subsystem}: ${s.calls} calls, ${s.errors} err, ${s.items} items`)
              .join("\n");
            summary.append(
              stat(
                tr("Used / Window", "已用 / 窗口"),
                win ? `${used.toLocaleString()} / ${win.toLocaleString()} (${pct}%)` : `${used.toLocaleString()} tokens`,
                "Current physical L1 prompt tokens sent on each model request vs. the server's configured context window (e.g. Strata 32K).",
              ),
              stat(
                "C99 Native Engine",
                `${bd.core_engine || "python"} · ABI v${bd.core_abi_version || 9} · ${hlth.bss_canaries_ok !== false ? "BSS Canaries OK" : "Canary Fault"}`,
                "Freestanding MISRA-C:2023 / NASA Power-of-10 ISO C99 core bound via stdlib ctypes with zero heap allocation, branchless SWAR popcount, and dual 64-bit BSS canary fences.",
              ),
              stat(
                tr("Flash-IO L3 Engine", "Flash-IO L3 引擎"),
                `${fio.engine || bd.core_engine || "python"} · ${fioDetail}`,
                "MFlashKV-inspired hardware-agnostic L3 I/O engine (works on CPU, Intel, AMD, ARM, and NVIDIA without CUDA). Uses 4 KiB extent coalescing, WRR High/Low QoS priority scheduling, per-request IoStatus fault isolation, and fsync-before-index durability.",
              ),
              stat(
                tr("C99 Profiler & Trace", "C99 性能分析与追踪"),
                `${prof.total_calls || 0} calls · ${prof.total_faults || 0} faults · ${prof.bss_canaries_ok !== false ? "OK" : "FAULT"}`,
                `Zero-allocation 256-slot C99 ABI v${bd.core_abi_version || 9} ring-buffer profiler.\nTimestamped trace log: ${prof.log_path || "<session>/log/c99_trace.jsonl"}\n${profSubTip || "No active subsystem calls recorded yet."}`,
              ),
              stat(
                "Virtual Context (3-Layer)",
                `${vc.hardware_tier || "adaptive"} · ${hlth.max_pages || 4096}p (${hlth.record_bytes || 104}B) · L1 ${shortTok(vc.l1_budget_tokens || 0)} · ${vc.effective_preset || "auto"} >=${vc.min_reliability_pct ?? 30}%`,
                "3-Layer Virtual Context MMU: L1 physical GPU/server window <-> L2 C99 Q15 Maximum-Reliability Spider Graph <-> L3 SSD FHVC v1 backing store (up to 4,096 verbatim pages).",
              ),
              stat(tr("System", "系统"), `${(bd.system_tokens || 0).toLocaleString()}`, "Tokens consumed by the system prompt and tool schema (switch to Compact Agent to cut ~750t down to ~40t)."),
              stat(tr("Tools", "工具"), `${(bd.tool_calls_tokens || 0).toLocaleString()}`, "Tokens held by bash tool calls and tool outputs; bulky old calls/outputs are prime candidates for L1 -> L3 SSD offloading."),
              stat(tr("Free headroom", "可用余量"), win ? `${(bd.free_tokens || 0).toLocaleString()}` : "—", "Remaining physical L1 tokens available for model thinking + generated output before hitting Max tokens."),
            );
            const saveDefault = async (key, value) => {
              await post("context-defaults", { key, value });
              window.freehandContextPopover?.refresh(true);
              renderBreakdown();
            };
            const modeSel = select([["agentic_full", "Agentic Full"], ["compact_agent", "Compact Agent (~140t)"], ["direct_chat", "Direct Chat (0-tool)"]],
              String(bd.prompt_mode || "agentic_full"), (v) => guard(() => saveDefault("prompt_mode", v))());
            const spiderSel = select([["auto", "Auto (Model-aware)"], ["strict", "Strict (Small <=8B)"], ["balanced", "Balanced (Frontier)"], ["deep", "Deep (3-hop)"]],
              String(bd.spider_preset || "auto"), (v) => guard(() => saveDefault("spider_preset", v))());
            const capSel = select([["100", "100% Full"], ["50", "50% Half"], ["40", "40% Claude-Code"], ["25", "25% Lean"]],
              String(bd.effective_cap_pct || 100), (v) => guard(() => saveDefault("effective_context_pct", Number(v)))());
            const ttlSel = select([["5m", "5 min (1.25x write)"], ["1h", "1 hour (2.0x write)"]],
              String(bd.cache_ttl || "5m"), (v) => guard(() => saveDefault("cache_ttl", v))());
            const calibBanner = buildCalibBanner(bd);
            const panel = el("div", "ctx-panel");
            panel.append(
              heading(tr("Pre-turn baseline & 3-Layer Virtual Context defaults", "首轮基线与三层虚拟上下文默认设置"),
                button(tr("Refresh", "刷新"), () => renderBreakdown(), "quiet-btn")),
              ...(calibBanner ? [calibBanner] : []),
              summary,
              card("Prompt mode", "Applied to Turn 1 of every new conversation.", modeSel),
              card("Spider cutoff", "Maximum-Reliability Path cutoff for 3-Layer Virtual Context (L3 SSD → L2 C99 → L1 GPU).", spiderSel),
              card("Effective cap", "Target active window cap to limit Context Rot.", capSel),
              card("Cache TTL", "Prompt prefix cache lifetime.", ttlSel),
              card("Preserve thinking in prefix", "Keep reasoning blocks in the sent prefix for KV reuse.",
                toggle(bd.preserve_thinking !== false, (on) => guard(() => saveDefault("keep_reasoning_items", on))(), "Preserve thinking in prefix")),
              settingGuide(
                tr("Context defaults guide", "上下文默认设置说明"),
                tr("Controls Turn-1 prompt size, active working-window cap, prefix cache TTL, and L2 Spider reliability filtering.",
                  "控制首轮提示词大小、有效工作窗口上限、前缀缓存 TTL 与 L2 蛛网可靠性过滤。"),
                tr("Effective cap: 25%–100% (Recommended: 50% Half or 40% Claude-Code) · Spider: Auto/Strict for <=8B & 8 GB VRAM · Prompt: Compact Agent for local models.",
                  "有效上限：25%–100%（推荐：50% 或 40%）· 蛛网：小模型/8GB 显存用自动或严格 · 提示词：本地模型推荐精简代理。"),
                tr("C99 Context Budget, Rolling Summary trigger threshold, L1 Spider budget, and provider KV cache reuse.",
                  "C99 上下文预算、滚动摘要触发阈值、L1 蛛网预算与服务端 KV 缓存命中率。"),
                tr("Lower Effective cap + Preserve thinking ON keeps KV hit rates >95% while avoiding Context Rot and VRAM paging.",
                  "适中的有效上限配合保留思考可保持 >95% KV 命中率，同时避免上下文退化与显存分页。"),
              ),
              text(tr("Start a conversation to inspect live virtual pages, Spider links, and 1-click L3 SSD Page-In.",
                "开始对话后即可查看实时虚拟页、蛛网连接与一键 L3 SSD 页面加载。")),
            );
            breakdownSlot.replaceChildren(panel);
          } catch (err) {
            if (active(body)) breakdownSlot.replaceChildren(text(err.message, "wb-error"));
          }
          return;
        }
        try {
          const ctx = await request("context-breakdown", { session: sid });
          if (!active(body)) return;
          const bd = ctx.breakdown || {};
          if (Number(bd.window_tokens) > 0) liveWindowTokens = Number(bd.window_tokens);
          liveEffectiveCapPct = Number(bd.effective_cap_pct || 100) || 100;
          syncedBudget = Number(bd.prebuffer_budget_tokens || 0) || 0;
          latestCalibration = bd.calibration || latestCalibration;
          const win = Number(bd.window_tokens) || 0;
          const used = Number(bd.used_tokens) || 0;
          const pct = Number(bd.used_percent) || 0;
          const totalParts = Math.max(1, (bd.system_tokens || 0) + (bd.messages_tokens || 0)
            + (bd.tool_calls_tokens || 0) + (bd.tool_outputs_tokens || 0) + (bd.reasoning_tokens || 0));
          const bar = el("div", "ctx-bar");
          const parts = [
            ["sys", tr("System", "系统"), bd.system_tokens || 0],
            ["msg", tr("Messages", "消息"), bd.messages_tokens || 0],
            ["tool", tr("Tool calls & outputs", "工具调用与输出"), (bd.tool_calls_tokens || 0) + (bd.tool_outputs_tokens || 0)],
            ["reason", tr("Reasoning", "推理"), bd.reasoning_tokens || 0],
          ];
          const denom = win > used ? win : totalParts;
          for (const [cls, lbl, tok] of parts) {
            if (!tok) continue;
            const segEl = el("span", `ctx-seg ctx-${cls}`);
            segEl.style.width = `${Math.max(1.5, Math.min(100, (tok * 100) / denom))}%`;
            segEl.title = `${lbl}: ${tok.toLocaleString()} tokens`;
            bar.append(segEl);
          }
          const summary = el("div", "ctx-grid");
          const stat = (lbl, val) => {
            const box = el("div", "ctx-stat");
            box.append(el("span", "", lbl), el("b", "", val));
            return box;
          };
          const isHot = bd.cache_state === "hot";
          const ttlText = isHot ? `${Math.floor((bd.ttl_remaining_s || 0) / 60)}m ${(bd.ttl_remaining_s || 0) % 60}s` : "0s";
          const cacheLabel = isHot
            ? `HOT · ${ttlText} · ${bd.cache_hit_pct ?? 0}% hit`
            : `COLD · $0 bust penalty · ${bd.cache_hit_pct ?? 0}% hit`;
          const breakevenVal = isHot && (bd.maskable_tokens || 0) > 0
            ? (bd.prune_breakeven_turns >= 999999 ? "∞" : `${bd.prune_breakeven_turns} turns`)
            : (isHot ? "—" : "0 turns (cold)");
          summary.append(
            stat(tr("Used / Window", "已用 / 窗口"), win ? `${used.toLocaleString()} / ${win.toLocaleString()} (${pct}%)`
              : `${used.toLocaleString()} tokens`),
            stat(tr("Prefix cache", "前缀缓存"), cacheLabel),
            stat(tr("Mask break-even", "裁剪回本轮数"), breakevenVal),
            stat(tr("System", "系统"), `${(bd.system_tokens || 0).toLocaleString()}`),
            stat(tr("Messages", "消息"), `${(bd.messages_tokens || 0).toLocaleString()}`),
            stat(tr("Tool outputs", "工具输出"), `${((bd.tool_calls_tokens || 0) + (bd.tool_outputs_tokens || 0)).toLocaleString()}`),
            stat(tr("Reasoning", "推理"), `${(bd.reasoning_tokens || 0).toLocaleString()}`),
            stat(tr("Free headroom", "可用余量"), win ? `${(bd.free_tokens || 0).toLocaleString()}` : "—"),
          );
          const focusInput = textBox("", "text", tr("Optional handoff focus (e.g. active bug, files)", "可选交接重点（如当前问题、文件）"));
          focusInput.title = tr("Optional focus keywords included in the copied handoff brief (does not modify the conversation).",
            "可选重点关键词，将附带在复制的交接摘要中（不会修改当前会话）。");
          const cacheWarning = isHot && bd.recommendation === "wait_cache_hot"
            ? tr(` Warning: prefix cache is HOT (~$${(bd.prune_bust_cost_usd || 0).toFixed(3)} re-write; wait for cold resume or >${bd.prune_breakeven_turns} turns).`,
              ` 注意：前缀缓存处于热态（重写约 $${(bd.prune_bust_cost_usd || 0).toFixed(3)}，建议等缓存过期或剩余超过 ${bd.prune_breakeven_turns} 轮再裁剪）。`)
            : "";
          const maskBtn = button(tr("Mask older observations", "遮蔽历史输出"), guard(async () => {
            if (!await danger(tr("Mask older tool observations?", "遮蔽历史工具输出？"),
              tr("Replaces raw tool outputs older than the 6 newest turns with compact 1-line pointers (full logs remain in log/outputs/).",
                "将最近 6 条之前的原始工具输出替换为单行摘要（完整日志保留在 log/outputs/）。") + cacheWarning,
              tr("Mask", "遮蔽"))) return;
            const res = await post("context-mask", { session: sid, keep_recent: 6, min_chars: 400, confirm: true });
            toast(res.masked_items
              ? tr(`Masked ${res.masked_items} observations (${res.saved_chars.toLocaleString()} chars freed)`,
                `已遮蔽 ${res.masked_items} 条输出（释放 ${res.saved_chars.toLocaleString()} 字符）`)
              : tr("No older verbose observations to mask.", "没有可遮蔽的历史冗长输出。"));
            window.freehandContextPopover?.refresh(true);
            renderBreakdown();
          }), "quiet-btn");
          maskBtn.title = tr("Replaces raw tool outputs older than the 6 newest turns (>400 chars) with compact 1-line pointers. Full logs remain saved in log/outputs/. Best run when cache is COLD.",
            "将最近 6 轮之前且超过 400 字符的原始工具输出替换为单行指针，完整日志仍保存在 log/outputs/ 中。建议在缓存处于 COLD 时执行。");
          const pruneBtn = button(tr("Prune bulky tool outputs", "裁剪冗长工具输出"), guard(async () => {
            if (!await danger(tr("Prune bulky tool outputs?", "裁剪冗长工具输出？"),
              tr("Trims historical tool outputs over 4,000 characters while keeping the 4 newest turns untouched.",
                "将裁剪超过 4,000 字符的历史工具输出，最近 4 条保持原样。") + cacheWarning, tr("Prune", "裁剪"))) return;
            const res = await post("context-prune", { session: sid, max_chars: 4000, keep_recent: 4, confirm: true });
            toast(res.pruned_items
              ? tr(`Pruned ${res.pruned_items} outputs (${res.saved_chars.toLocaleString()} chars saved)`,
                `已裁剪 ${res.pruned_items} 条输出（释放 ${res.saved_chars.toLocaleString()} 字符）`)
              : tr("No bulky historical tool outputs found.", "没有需要裁剪的冗长历史输出。"));
            window.freehandContextPopover?.refresh(true);
            renderBreakdown();
          }), "quiet-btn");
          pruneBtn.title = tr("Truncates oversized historical tool outputs above 4,000 characters while keeping the 4 newest turns intact. Reduces L1 prompt pressure without deleting recent context.",
            "截断超过 4,000 字符的历史冗长工具输出，同时完整保留最近 4 轮内容，降低 L1 提示词压力。");
          const handoffBtn = button(tr("Copy handoff brief", "复制交接摘要"), guard(async () => {
            const res = await post("context-handoff", { session: sid, focus: focusInput.value });
            await copy(res.markdown || "");
            toast(tr("Handoff brief copied to clipboard", "交接摘要已复制到剪贴板"));
          }), "quiet-btn");
          handoffBtn.title = tr("Generates and copies a structured Markdown checkpoint (goal, modified files, focus, next steps) to paste into a fresh conversation with $0 KV cache impact.",
            "生成并复制结构化 Markdown 交接摘要（目标、修改文件、重点与下一步），便于粘贴到新会话继续工作，不影响当前缓存。");
          const refreshBtn = button(tr("Refresh", "刷新"), () => renderBreakdown(), "quiet-btn");
          // Interactive SSD Block Grid -> Pre-Buffer Bridge -> GPU widget.
          const bridgeHost = el("div", "ssd-bridge-card");
          const pinnedSet = new Set([1]);
          let bridgeSearch = "";
          const renderBridgeGrid = async () => {
            try {
              const br = await request("ssd-bridge", { session: sid });
              if (!active(body)) return;
              const flow = el("div", "ssd-bridge-flow");
              const ssdNode = el("span", "ssd-flow-node",
                `SSD: ${br.block_count} blocks (${size((br.index_bytes || 0) + (br.data_bytes || 0))})`);
              ssdNode.title = `Content-addressed FHBI v1 index (${br.index_bytes} B) + deduplicated value log (${br.data_bytes} B), gen #${br.sync_generation}.`;
              const brNode = el("span", "ssd-flow-node bridge",
                `Pre-Buffer Bridge: ${br.staged_count} staged · ${br.archived_count} archived`);
              brNode.title = "Strict ascending order staging bridge sending pinned + matched + recent blocks into GPU memory.";
              const gpuNode = el("span", "ssd-flow-node gpu", isHot ? "GPU: HOT" : "GPU: COLD");
              gpuNode.title = isHot
                ? "GPU KV prefix is currently HOT; stage only when COLD or when you want a smaller working prefix."
                : "GPU KV prefix is COLD ($0 cache bust); ideal moment to stage selected blocks from SSD.";
              flow.append(ssdNode, el("span", "", "→"), brNode, el("span", "", "→"), gpuNode);

              const gridBox = el("div", "ssd-block-grid");
              const q = bridgeSearch.trim().toLowerCase();
              const tileMeta = [];
              for (const blk of (br.blocks || [])) {
                const isBase = blk.block_id === 1;
                const isPinned = isBase || pinnedSet.has(blk.block_id);
                const previewLower = String(blk.preview || "").toLowerCase();
                const matches = Boolean(q && previewLower.includes(q));
                const tile = el("button", "ssd-tile"
                  + (isBase ? " is-base" : "")
                  + (isPinned ? " is-pinned" : "")
                  + (blk.archived ? " is-archived" : "")
                  + (matches ? " is-match" : ""));
                tile.type = "button";
                tile.title = `Block #${blk.block_id} · ${blk.tokens} tok · key=${blk.content_key}`
                  + (blk.archived ? " · ARCHIVED ON SSD (click to restore verbatim)" : isBase ? " · Pinned base" : " · Click to pin/unpin for Pre-Buffer Bridge")
                  + (blk.preview ? `\n${blk.preview}` : "");
                const top = el("span", "ssd-tile-id");
                top.append(el("span", "", `#${blk.block_id}`),
                  el("span", "", blk.archived ? "SSD" : isBase ? "BASE" : isPinned ? "PIN" : "GPU"));
                tile.append(top, el("span", "ssd-tile-meta", `${blk.tokens}t · ${blk.content_key}`));
                tile.addEventListener("click", guard(async () => {
                  if (blk.archived) {
                    const res = await post("ssd-bridge-restore", { session: sid, block_id: blk.block_id, confirm: true });
                    toast(`Restored SSD block #${res.restored_block_id} verbatim (CRC64 verified).`);
                    renderBreakdown();
                    return;
                  }
                  if (isBase) return;
                  if (pinnedSet.has(blk.block_id)) pinnedSet.delete(blk.block_id);
                  else pinnedSet.add(blk.block_id);
                  renderBridgeGrid();
                }));
                tileMeta.push([tile, previewLower]);
                gridBox.append(tile);
              }
              const ctrlRow = el("div", "ssd-bridge-controls");
              const searchBox = el("input");
              searchBox.type = "search";
              searchBox.placeholder = tr("Filter SSD blocks / Bridge keywords…", "筛选 SSD 块或桥接关键词…");
              searchBox.value = bridgeSearch;
              // Filter matches in-place without rebuilding DOM (prevents input focus loss & flicker).
              searchBox.addEventListener("input", () => {
                bridgeSearch = searchBox.value;
                const needle = bridgeSearch.trim().toLowerCase();
                for (const [tileEl, previewLower] of tileMeta) {
                  tileEl.classList.toggle("is-match", Boolean(needle && previewLower.includes(needle)));
                }
              });
              const budgetSel = el("select");
              budgetSel.title = "Persisted L1 / Pre-Buffer Bridge token budget (synced with Spider Bridge).";
              for (const [bVal, bTxt] of [
                [0, tr("Auto budget", "自动预算")], [2048, "2k tokens"], [4096, "4k tokens"],
                [8192, "8k tokens"], [16384, "16k tokens"], [32768, "32k tokens"],
                [65536, "64k tokens"], [131072, "128k tokens"], [262144, "256k tokens"],
                [524288, "512k tokens"], [1048576, "1M tokens"],
              ]) {
                const o = el("option", "", bTxt);
                o.value = String(bVal);
                o.selected = syncedBudget === bVal;
                budgetSel.append(o);
              }
              budgetSelectRefs.add(budgetSel);
              budgetSel.addEventListener("change", guard(async () => {
                await persistBudget(Number(budgetSel.value));
                renderVctxSpider();
              }));
              const stageBtn = button(tr("Stage Selected → GPU Pre-Buffer", "将所选块桥接至 GPU"), guard(async () => {
                const res = await post("ssd-bridge-stage", {
                  session: sid, confirm: true, focus: bridgeSearch,
                  pinned_blocks: [...pinnedSet], budget_tokens: syncedBudget, keep_recent: 4,
                });
                const savedPct = res.plan_report?.saved_percent ?? 0;
                toast(res.archived_items
                  ? `Bridged blocks [${(res.staged_ids || []).join(", ")}] to GPU · archived ${res.archived_items} blocks (${savedPct}% saved).`
                  : `Indexed ${res.bridge?.block_count || 0} blocks on SSD; all fit inside Pre-Buffer budget.`);
                renderBreakdown();
              }), "ink");
              stageBtn.title = "Keep Block #1, pinned tiles, keyword matches, and recent tail in GPU memory; archive unselected blocks as 1-line SSD pointers (1-click restorable).";
              ctrlRow.append(searchBox, budgetSel, stageBtn);
              bridgeHost.replaceChildren(
                heading("SSD Block Grid → Pre-Buffer Bridge → GPU"),
                flow,
                gridBox,
                ctrlRow,
                settingGuide(
                  tr("SSD Pre-Buffer Bridge guide", "SSD 预缓存桥接说明"),
                  tr("Stages Block #1, pinned tiles, keyword matches, and recent blocks into GPU L1 while archiving unselected blocks verbatim on SSD (FHBI v1 + CRC64).",
                    "将 #1 基础块、已固定块、关键词匹配块与最近块暂存至 GPU L1，其余块原样归档到 SSD（FHBI v1 + CRC64）。"),
                  tr("Budget: Auto or 2K–1M tokens (synced with Spider L1 budget) · Recommended: Auto or 32K on 8 GB VRAM / 16 GB RAM.",
                    "预算：自动或 2K–1M tokens（与蛛网 L1 预算同步）· 推荐：自动，8GB 显存/16GB 内存推荐 32K。"),
                  tr("Persisted prebuffer_budget_tokens, C99 SSD Bridge planner, and VCTX L3 backing store.",
                    "持久化 prebuffer_budget_tokens、C99 SSD 桥接规划器与 VCTX L3 后端存储。"),
                  tr("Budget selection stays saved across refreshes and staging clicks. Clicking any SSD tile restores it verbatim in O(1).",
                    "所选预算在刷新与桥接后保持不变，不会跳回自动。点击任意 SSD 块可 O(1) 原样恢复。"),
                ),
              );
            } catch (err) {
              if (active(body)) bridgeHost.replaceChildren(text(err?.message || "SSD Bridge unavailable", "wb-error"));
            }
          };

          // 3-Layer Virtual Context & Maximum-Reliability Spider Chain Bridge card (C99 ABI v9).
          const vctxHost = el("div", "ssd-bridge-card vctx-spider-card");
          const vctxPinned = new Set([1]);
          let vctxQuery = "";
          let vctxPreset = String(bd.spider_preset || "auto");
          let vctxCutoffPct = 0;
          let vctxMaxHops = -1;
          let vctxSymWeightPct = -1;
          const renderVctxSpider = async () => {
            try {
              const plan = await request("vctx-spider", {
                session: sid,
                query: vctxQuery,
                preset: vctxPreset,
                budget_tokens: String(syncedBudget || 0),
                min_reliability_pct: String(vctxCutoffPct || 0),
                max_hops: String(vctxMaxHops),
                symbol_weight_pct: String(vctxSymWeightPct),
              });
              if (!active(body)) return;
              const rep = plan.report || {};
              const pr = plan.preset || {};
              const hlth = plan.health || {};
              const fio = plan.flash_io || {};
              const fioLast = fio.last_batch || {};
              const fioWr = fio.write_stats || {};
              const prof = plan.c99_profiler || {};
              const flow = el("div", "ssd-bridge-flow");
              const l3Node = el("span", "ssd-flow-node",
                `L3 SSD: ${rep.total_pages || 0}/${hlth.max_pages || 4096}p (${shortTok(rep.virtual_total_tokens || 0)} virtual)`);
              l3Node.title = `L3 NVMe/SSD Virtual Context Backing Store\n• Format: FHVC v1 dual-CRC64 (${hlth.record_bytes || 104}B/record, epoch #${plan.sync_epoch || 0})\n• Capacity: up to ${hlth.max_pages || 4096} verbatim pages (~2M-4M virtual tokens)\n• Durability: single-FD batched writes (${fioWr.append_payloads || 0} payloads, ${((fioWr.append_bytes_written || 0) / 1024).toFixed(1)} KB) with fsync before atomic .idx replace.`;
              const fioNode = el("span", "ssd-flow-node",
                fioLast.total_requests
                  ? `Flash-IO (ABI v${fio.abi_version || plan.abi_version || 8}): ${fioLast.wave_count || 0}w · ${fioLast.extent_count || 0}ext (${fioLast.coalesced_requests || 0} merged) · WRR ${fioLast.high_priority_count || 0}H/${fioLast.low_priority_count || 0}L · ${fioLast.fault_count || 0} faults`
                  : `Flash-IO (ABI v${fio.abi_version || plan.abi_version || 8}): ${fioWr.append_payloads || 0} writes · 4 KiB WRR · ${prof.total_calls || 0} C99 calls (${prof.total_faults || 0} err)`);
              fioNode.title = `Hardware-Agnostic Flash-IO & C99 Profiler (${fio.engine || plan.engine} ABI v${fio.abi_version || plan.abi_version || 8})\n• Hardware Mode: zero CUDA/kernel lock-in (CPU, Intel, AMD, ARM, GTX 1000+, RTX)\n• Read Pipeline: 2-phase waves (depth ${fio.default_wave_depth || 64}), 4 KiB extent coalescing (Fused/Pipelined), O(N) monotonic fast-path\n• QoS Arbitration: WRR High (pinned/active) vs Low (speculative/verify)\n• Fault Isolation: per-request IoStatus (SUCCESS / BOUNDS_ERR / IO_ERR / CORRUPT_CRC)\n• C99 Trace Log: ${prof.log_path || "log/c99_trace.jsonl"} (${prof.total_calls || 0} calls, ${prof.total_faults || 0} faults, BSS Canaries: ${fio.bss_canaries_ok !== false ? "OK" : "FAULT"})`;
              const l2Node = el("span", "ssd-flow-node bridge",
                `L2 Spider (${pr.effective_preset || "balanced"} · >=${pr.min_reliability_pct ?? 30}% · ${rep.spider_hops_executed ?? 0}/${pr.max_hops ?? 3}h): ${rep.pruned_weak_edges || 0} weak pruned`);
              l2Node.title = `L2 C99 Maximum-Reliability Spider Chain Bridge\n• Engine: C99 ABI v${plan.abi_version || 8} (${plan.engine}) · BSS Canaries: ${hlth.bss_canaries_ok !== false ? "OK" : "FAULT"}\n• Scoring: Q15 fixed-point Dual Bloom (Symbol ${pr.symbol_weight_pct ?? 65}% / Keyword ${100 - (pr.symbol_weight_pct ?? 65)}%) with branchless zero-overlap short-circuit\n• Hallucination Guard: prunes weak branches below ${pr.min_reliability_pct ?? 30}% reliability (${rep.pruned_weak_edges || 0} pruned across ${rep.spider_hops_executed ?? 0} hops).`;
              const l1Node = el("span", "ssd-flow-node gpu",
                `L1 GPU (${pr.hardware_tier || "adaptive"}): ${rep.staged_pages || 0}p · ${shortTok(rep.staged_tokens || 0)} / ${shortTok(pr.l1_budget_tokens || 0)}`);
              l1Node.title = `L1 Physical Working Window (${pr.hardware_tier || "adaptive"})\n• Staged: ${rep.staged_pages || 0} pages (${shortTok(rep.staged_tokens || 0)} tokens) within ${shortTok(pr.l1_budget_tokens || 0)} budget\n• Savings: ${rep.saved_percent ?? 0}% virtual tokens kept off GPU on L3 SSD with verbatim O(1) page-in.`;
              flow.append(l3Node, el("span", "", "→"), fioNode, el("span", "", "→"), l2Node, el("span", "", "→"), l1Node);

              const gridBox = el("div", "ssd-block-grid");
              for (const pg of (plan.pages || []).slice(0, 128)) {
                const isBase = pg.page_id === 1;
                const isPinned = isBase || vctxPinned.has(pg.page_id);
                const isPagedOut = pg.is_paged_out !== undefined ? Boolean(pg.is_paged_out) : pg.layer === "L3_SSD";
                const qosClass = isPinned ? "HIGH (WRR Priority)" : "LOW (WRR Speculative)";
                const linksTxt = (pg.links || []).map((l) => `#${l.target_id}(${l.weight_pct}%)`).join(" ");
                const tile = el("button", "ssd-tile"
                  + (isBase ? " is-base" : "")
                  + (isPinned ? " is-pinned" : "")
                  + (isPagedOut ? " is-archived" : "")
                  + (pg.reliability_pct >= (pr.min_reliability_pct || 30) ? " is-match" : ""));
                tile.type = "button";
                tile.title = `Virtual Page #${pg.page_id}\n`
                  + `• Residence: ${pg.resident_layer || (isPagedOut ? "L3_SSD" : "L1_GPU")} (Planned: ${pg.staged ? "STAGE -> L1" : "KEEP ON L3"})\n`
                  + `• Flash-IO QoS: ${qosClass} · Offset: ${pg.payload_offset_u64 || 0}B · Size: ${pg.payload_bytes_u32 || 0}B · CRC64: ${pg.crc64_hex || ""}\n`
                  + `• Spider Q15 Reliability: ${pg.reliability_pct}% (${pg.reliability_q15 || 0}/32768) · Tokens: ${pg.token_count}`
                  + (pg.micro_offloaded ? " · Micro-offloaded tool output" : "")
                  + (linksTxt ? `\n• Spider Outgoing Links: ${linksTxt}` : "")
                  + (isPagedOut ? "\n• Action: Click to Page-In verbatim from L3 SSD (FNV-64a CRC verified)" : isBase ? "\n• Action: Pinned system base page" : "\n• Action: Click to pin/unpin in L1 Spider Bridge")
                  + (pg.preview ? `\n\nPreview: ${pg.preview}` : "");
                const top = el("span", "ssd-tile-id");
                top.append(el("span", "", `#${pg.page_id}`),
                  el("span", "", isBase ? "BASE" : isPagedOut ? "L3" : isPinned ? "PIN" : "L1"));
                tile.append(
                  top,
                  el("span", "ssd-tile-meta vctx-tile-rel", `${pg.reliability_pct}% · ${pg.token_count}t`),
                );
                if (linksTxt) {
                  tile.append(el("span", "ssd-tile-meta vctx-tile-links", `→ ${linksTxt}`));
                }
                tile.addEventListener("click", guard(async () => {
                  if (isPagedOut && pg.page_id >= 2) {
                    const res = await post("vctx-pagein", { session: sid, page_id: pg.page_id, confirm: true });
                    toast(`Paged-in virtual page #${res.paged_in_page_id} verbatim from L3 SSD (FNV-64a verified).`);
                    window.freehandContextPopover?.refresh(true);
                    renderBreakdown();
                    return;
                  }
                  if (isBase) return;
                  if (vctxPinned.has(pg.page_id)) vctxPinned.delete(pg.page_id);
                  else vctxPinned.add(pg.page_id);
                  renderVctxSpider();
                }));
                gridBox.append(tile);
              }
              const ctrlRow = el("div", "ssd-bridge-controls");
              const qBox = el("input");
              qBox.type = "search";
              qBox.placeholder = "Query symbols / paths / keywords for Spider Path…";
              qBox.value = vctxQuery;
              qBox.addEventListener("change", () => { vctxQuery = qBox.value; renderVctxSpider(); });
              const presetSel = el("select");
              presetSel.title = "Maximum-Reliability Spider Cutoff preset (Strict for <=8B local models, Balanced for Frontier/multi-GPU, Deep for 3-hop sweeps).";
              for (const [pVal, pTxt] of [
                ["auto", "Auto (Model-aware)"],
                ["strict", "Strict (Small <=8B)"],
                ["balanced", "Balanced (Frontier)"],
                ["deep", "Deep (3-hop)"],
              ]) {
                const o = el("option", "", pTxt);
                o.value = pVal;
                o.selected = vctxPreset === pVal;
                presetSel.append(o);
              }
              presetSel.addEventListener("change", () => {
                vctxPreset = presetSel.value; vctxCutoffPct = 0; vctxMaxHops = -1; vctxSymWeightPct = -1;
                renderVctxSpider();
              });
              const cutoffSel = el("select");
              cutoffSel.title = "Hard Q15 reliability cutoff: weak Spider branches below this percentage are pruned immediately.";
              for (const [cVal, cTxt] of [[0, "Cutoff: Preset"], [20, "Cutoff >=20%"], [30, "Cutoff >=30%"],
                [45, "Cutoff >=45%"], [60, "Cutoff >=60%"], [75, "Cutoff >=75%"]]) {
                const o = el("option", "", cTxt);
                o.value = String(cVal);
                o.selected = vctxCutoffPct === cVal;
                cutoffSel.append(o);
              }
              cutoffSel.addEventListener("change", () => { vctxCutoffPct = Number(cutoffSel.value); renderVctxSpider(); });
              const hopSel = el("select");
              hopSel.title = "Maximum Spider Chain relaxation hops (0 = direct Bloom match only, 1-3 = multi-hop reliable branches).";
              for (const [hVal, hTxt] of [[-1, "Hops: Preset"], [1, "1 hop"], [2, "2 hops"], [3, "3 hops"]]) {
                const o = el("option", "", hTxt);
                o.value = String(hVal);
                o.selected = vctxMaxHops === hVal;
                hopSel.append(o);
              }
              hopSel.addEventListener("change", () => { vctxMaxHops = Number(hopSel.value); renderVctxSpider(); });
              const symSel = el("select");
              symSel.title = "Code-Symbol Bloom vs Natural-Language Keyword Bloom blend weight.";
              for (const [wVal, wTxt] of [[-1, "Symbol: Preset"], [50, "Symbol 50%"], [65, "Symbol 65%"], [80, "Symbol 80%"], [100, "Symbol 100%"]]) {
                const o = el("option", "", wTxt);
                o.value = String(wVal);
                o.selected = vctxSymWeightPct === wVal;
                symSel.append(o);
              }
              symSel.addEventListener("change", () => { vctxSymWeightPct = Number(symSel.value); renderVctxSpider(); });
              const capSel = el("select");
              capSel.title = "Persisted L1 physical GPU/Cloud token budget (synced with SSD Pre-Buffer Bridge).";
              for (const [bVal, bTxt] of [
                [0, tr("Auto L1 (Hardware)", "自动 L1（硬件自适应）")], [2048, "2k L1"], [4096, "4k L1"],
                [8192, "8k L1"], [16384, "16k L1"], [32768, "32k L1"],
                [65536, "64k L1"], [131072, "128k L1"], [262144, "256k L1"], [524288, "512k L1"], [1048576, "1M L1"],
              ]) {
                const o = el("option", "", bTxt);
                o.value = String(bVal);
                o.selected = syncedBudget === bVal;
                capSel.append(o);
              }
              budgetSelectRefs.add(capSel);
              capSel.addEventListener("change", guard(async () => {
                await persistBudget(Number(capSel.value));
                renderVctxSpider();
              }));
              const verifyBtn = button(tr("Verify L3 CRC64 & Canaries", "校验 L3 CRC64 与金丝雀"), guard(async () => {
                const res = await request("vctx-verify", { session: sid });
                const vf = res.flash_io || {};
                toast(res.ok
                  ? `Verified ${res.pages_checked} L3 pages (${vf.wave_count || 0}w/${vf.extent_count || 0}ext, ${vf.coalesced_requests || 0} merged, WRR ${vf.high_priority_count || 0}H/${vf.low_priority_count || 0}L) · C99 ABI v${vf.abi_version || res.health?.abi_version || 9} Canaries OK.`
                  : `Integrity fault detected: index_crc=${res.index_crc_ok}, corrupt_pages=${res.pages_corrupt}, faults=${vf.fault_count || 0}, canaries=${res.health?.bss_canaries_ok}.`);
                renderVctxSpider();
              }), "quiet-btn");
              verifyBtn.title = "Re-read FHVC v1 dual-CRC64 index, verify every L3 page payload FNV-64a checksum on disk, and check C99 static BSS canary fences.";
              const stageSpiderBtn = button(tr("Stage Reliable Spider Path → L1 GPU", "桥接高可靠蛛网路径 → L1 GPU"), guard(async () => {
                const res = await post("vctx-spider-stage", {
                  session: sid, confirm: true, focus: qBox.value,
                  pinned_pages: [...vctxPinned], budget_tokens: syncedBudget, preset: vctxPreset,
                  min_reliability_pct: vctxCutoffPct, max_hops: vctxMaxHops, symbol_weight_pct: vctxSymWeightPct,
                });
                const saved = res.report?.saved_percent ?? 0;
                const pruned = res.report?.pruned_weak_edges ?? 0;
                toast(res.paged_out_items
                  ? `Spider Bridge staged ${res.staged_page_ids?.length || 0} reliable pages · paged out ${res.paged_out_items} (${saved}% saved · ${pruned} weak links pruned).`
                  : `All ${res.report?.total_pages || 0} virtual pages fit inside L1 budget (${pruned} weak links pruned).`);
                window.freehandContextPopover?.refresh(true);
                renderBreakdown();
              }), "ink");
              stageSpiderBtn.title = "Run C99 Q15 Maximum-Reliability Path search, prune weak hallucination edges below cutoff, stage reliable causal branches to L1, and page out the rest to L3 NVMe/SSD.";
              ctrlRow.append(qBox, presetSel, cutoffSel, hopSel, symSel, capSel, verifyBtn, stageSpiderBtn);
              vctxHost.replaceChildren(
                heading("3-Layer Virtual Context & Spider Chain Bridge (L3 SSD → L2 C99 → L1 GPU)"),
                flow,
                text(tr("Tiles stay in L1 GPU while under 75% of L1 budget to preserve HOT KV cache. Click tiles to pin/restore; click Stage to offload unselected bulky pages to L3 SSD.",
                  "在 L1 预算低于 75% 时页面保留在 L1 GPU 以维持 HOT KV 缓存。点击卡片可固定或从 L3 恢复；点击 Stage 可将未选中的大块页面卸载到 L3 SSD。"), "lede"),
                gridBox,
                ctrlRow,
                settingGuide(
                  tr("Spider Chain Bridge guide", "蛛网链路桥接说明"),
                  tr("Computes Q15 fixed-point Dual-Bloom causal reliability paths in C99, pruning weak hallucination edges below cutoff before staging top branches into L1.",
                    "在 C99 中计算 Q15 定点双布隆因果可靠路径，在暂存高可靠分支到 L1 前剪除低于阈值的弱连接。"),
                  tr("Cutoff: 20%–75% (Rec: >=45% Strict / >=30% Balanced) · Hops: 1–3 (Rec: 2) · Symbol weight: 50%–100% (Rec: 65%–70%) · L1 Budget: Auto or 2K–1M.",
                    "阈值：20%–75%（推荐：严格 >=45% / 均衡 >=30%）· 跳数：1–3（推荐 2）· 符号权重：50%–100%（推荐 65%–70%）· L1 预算：自动或 2K–1M。"),
                  tr("C99 VCTX Pager, Spider Graph solver, Flash-IO WRR High/Low priority queues, and L1/L3 residency.",
                    "C99 VCTX 分页器、蛛网图求解器、Flash-IO WRR 高/低优先级队列与 L1/L3 驻留状态。"),
                  tr("Higher cutoff/strict preset keeps small/compact models focused and fast; deeper hops recall older cross-file links at higher token cost.",
                    "更高阈值/严格模式让小模型更专注更快；更多跳数可召回更早的跨文件关联但消耗更多 tokens。"),
                ),
              );
            } catch (err) {
              if (active(body)) vctxHost.replaceChildren(text(err?.message || "3-Layer Virtual Context unavailable", "wb-error"));
            }
          };

          const calibBanner = buildCalibBanner(bd);
          const panel = el("div", "ctx-panel");
          panel.append(
            heading(tr("Context window breakdown", "上下文窗口明细"), refreshBtn),
            ...(calibBanner ? [calibBanner] : []),
            bar, summary,
            vctxHost,
            bridgeHost,
            card(tr("Manual context actions", "手动上下文操作"),
              tr("Inspect prefix cache economics, mask/prune bulky logs, or copy a structured checkpoint — never runs without your click.",
                "查看前缀缓存收益、遮蔽/裁剪冗长日志或导出交接摘要——仅在你手动点击时执行。"),
              focusInput),
            actions("", maskBtn, pruneBtn, handoffBtn),
            settingGuide(
              tr("Manual context actions guide", "手动上下文操作说明"),
              tr("Three opt-in tools: Mask replaces old >400-char outputs (keeps last 6 turns); Prune trims >4,000-char outputs (keeps last 4 turns); Handoff copies a Markdown checkpoint.",
                "三项手动工具：遮蔽将 6 轮前 >400 字符输出替换为指针；裁剪将 4 轮前 >4,000 字符输出截断；交接复制 Markdown 摘要。"),
              tr("Mask: >400 chars, keeps 6 turns · Prune: >4,000 chars, keeps 4 turns · Recommended: run Mask/Prune when cache is COLD, or copy Handoff anytime.",
                "遮蔽：>400 字符，保留 6 轮 · 裁剪：>4,000 字符，保留 4 轮 · 推荐：在缓存 COLD 时执行遮蔽/裁剪，随时可复制交接摘要。"),
              tr("Active session transcript tokens, prefix cache HOT/COLD state, and L1 free headroom (raw logs remain archived on disk).",
                "当前会话上下文 token 数、前缀缓存热/冷状态与 L1 可用余量（原始日志均保留在磁盘）。"),
              tr("Frees bulky log tokens immediately without losing recent edits. Running Mask/Prune while HOT re-prefills the prefix once; Handoff never touches the active session.",
                "立即释放冗长日志占用的 tokens 而不丢失近期改动。HOT 时执行会触发一次前缀重算；交接摘要不会修改当前会话。"),
            ),
          );
          breakdownSlot.replaceChildren(panel);
          renderVctxSpider();
          renderBridgeGrid();
        } catch (err) {
          if (active(body)) breakdownSlot.replaceChildren(text(err.message, "wb-error"));
        }
      };
      const draw = () => {
        const current = scope === "current";
        const saved = current ? view.state.compaction || {} : defaults;
        let enabled = Boolean(saved.enabled);
        const threshold = textBox(saved.threshold_tokens ?? "", "number", tr("Auto", "自动"));
        const reserve = textBox(saved.reserve_tokens ?? 16384, "number");
        const recent = textBox(saved.keep_recent_tokens ?? 20000, "number");
        threshold.min = "1";
        reserve.min = recent.min = "0";
        threshold.setAttribute("aria-label", tr("Start at (tokens)", "触发阈值（tokens）"));
        reserve.setAttribute("aria-label", tr("Headroom (tokens)", "预留空间（tokens）"));
        recent.setAttribute("aria-label", tr("Keep recent (tokens)", "保留最近（tokens）"));
        const overrides = field(tr("Per-model overrides (JSON)", "按模型覆盖（JSON）"),
          saved.model_overrides ? JSON.stringify(saved.model_overrides, null, 2) : "", "textarea");
        overrides.input.placeholder = '{ "openai-chat/Nanbeige/Nanbeige4.3-3B-GGUF": { "threshold_tokens": 24000, "l1_budget_tokens": 24000, "spider_preset": "strict", "min_reliability_pct": 45, "max_hops": 2 } }';
        const modelTemplates = Array.isArray(data.model_templates) && data.model_templates.length
          ? data.model_templates : [];
        const activeProv = String(data.values?.provider || "openai-chat");
        const activeMod = String((current ? view.state?.model : data.values?.model) || view.next?.model || "");
        const defaultKey = activeMod ? `${activeProv}/${activeMod}` : (modelTemplates[1]?.example_key || "openai-chat/model-name");
        const tplRow = el("div", "ssd-bridge-controls");
        const tplKeyInput = textBox(defaultKey, "text", "provider/model-id");
        tplKeyInput.title = "Target provider/model key for the inserted override template.";
        const tplSelect = el("select");
        tplSelect.title = "Choose a calibrated model-size profile spanning 0.5B–1B ultra-small edge models up to 1M–2M extreme frontier models.";
        for (const tpl of modelTemplates) {
          const opt = el("option", "", tpl.label);
          opt.value = tpl.id;
          tplSelect.append(opt);
        }
        const applyTplBtn = button(tr("Insert model template", "插入模型模板"), () => {
          const picked = modelTemplates.find((t) => t.id === tplSelect.value);
          if (!picked) return;
          let obj = {};
          const raw = overrides.input.value.trim();
          if (raw) {
            try {
              const parsed = JSON.parse(raw);
              if (parsed && typeof parsed === "object" && !Array.isArray(parsed)) obj = parsed;
            } catch {
              toast("Existing JSON is invalid; fix syntax before inserting a template.");
              return;
            }
          }
          const key = tplKeyInput.value.trim() || picked.example_key;
          if (!key.includes("/")) {
            toast("Model override key must use provider/model format (e.g. openai-chat/model-id).");
            return;
          }
          obj[key] = { ...picked.override };
          overrides.input.value = JSON.stringify(obj, null, 2);
          toast(`Inserted ${picked.label} template for ${key}. Click Save to apply.`);
        }, "quiet-btn");
        const applyFormBtn = button(tr("Apply to budgets", "应用到预算"), guard(async () => {
          const picked = modelTemplates.find((t) => t.id === tplSelect.value);
          if (!picked) return;
          threshold.value = String(picked.override.threshold_tokens ?? "");
          reserve.value = String(picked.override.reserve_tokens ?? 16384);
          recent.value = String(picked.override.keep_recent_tokens ?? 20000);
          if (Number(picked.override.l1_budget_tokens) > 0) {
            await persistBudget(Number(picked.override.l1_budget_tokens));
          }
          updateCompactionWarnings();
          toast(`Loaded ${picked.label} token budgets into the form. Click Save to apply.`);
        }), "quiet-btn");
        tplRow.append(tplSelect, tplKeyInput, applyTplBtn, applyFormBtn);
        const overrideBox = disclosure(tr("Per-model overrides", "按模型覆盖"),
          ...(modelTemplates.length ? [card(tr("Model-size template", "模型规模模板"),
            tr("Pick a calibrated profile from 0.5B–1B edge models to multi-GPU Spark & 1M–2M extreme frontier models.",
              "从 0.5B–1B 超小模型到多卡 Spark 与 1M–2M 前沿大模型选择校准模板。"), tplRow)] : []),
          overrides.wrap);
        const tuning = el("div", "settings-block");
        const getActiveWindow = () => Number(liveWindowTokens || view.state?.context_window || data.values?.context_window || 32768) || 32768;
        const getEffWindow = () => {
          const w = getActiveWindow();
          return liveEffectiveCapPct >= 25 && liveEffectiveCapPct < 100
            ? Math.max(Math.min(w, 2048), Math.floor((w * liveEffectiveCapPct) / 100))
            : w;
        };
        const warnBanner = el("div", "ctx-guard-warn");
        warnBanner.hidden = true;
        const updateCompactionWarnings = () => {
          const msgs = [];
          const effWin = getEffWindow();
          const thrRaw = threshold.value.trim();
          const thr = thrRaw ? Number(thrRaw) : 0;
          const resv = Number(reserve.value || 0);
          const rec = Number(recent.value || 0);
          const recHeadroom = Math.max(1024, Math.min(16384, Math.round(effWin * 0.2)));
          const effStart = thr > 0 ? Math.min(thr, Math.max(1, effWin - resv)) : Math.max(1, effWin - resv);
          const t = (s) => (window.freehandTranslate ? window.freehandTranslate(s) : s);
          if (enabled && resv === 0) {
            msgs.push(t("Headroom is 0 tokens — replies can hit Max tokens before compaction fires. Set Headroom >= 1,024 (recommended: {REC} tok).").replace("{REC}", recHeadroom.toLocaleString()));
          }
          if (enabled && rec === 0) {
            msgs.push(t("Keep recent is 0 tokens — compaction will summarize away even the latest messages. Set Keep recent >= 1,024 (recommended: {REC} tok).").replace("{REC}", Math.max(1024, Math.min(20000, Math.round(effStart * 0.3))).toLocaleString()));
          }
          if (enabled && thr > 0 && thr < Math.min(4096, Math.round(effWin * 0.25))) {
            msgs.push(t("Start at ({THR} tok) is very low for an effective {WIN}-token window — compaction will fire almost every turn. Leave empty (Auto) or set >= {MIN}.").replace("{THR}", thr.toLocaleString()).replace("{WIN}", effWin.toLocaleString()).replace("{MIN}", Math.round(effWin * 0.7).toLocaleString()));
          }
          if (enabled && rec > 0 && rec >= effStart) {
            msgs.push(t("Keep recent ({REC} tok) is >= Start at ({START} tok), which causes repeated compaction loops. Set Keep recent <= {MAX} tokens.").replace("{REC}", rec.toLocaleString()).replace("{START}", effStart.toLocaleString()).replace("{MAX}", Math.round(effStart * 0.4).toLocaleString()));
          }
          if (enabled && resv > 0 && (resv < 1024 || resv >= Math.round(effWin * 0.5))) {
            msgs.push(t("Headroom ({RES} tok) is unusual for an effective {WIN}-token window (recommended: {REC} tok).").replace("{RES}", resv.toLocaleString()).replace("{WIN}", effWin.toLocaleString()).replace("{REC}", recHeadroom.toLocaleString()));
          }
          if (msgs.length) {
            warnBanner.textContent = "⚠ " + msgs.join(" ");
            warnBanner.hidden = false;
          } else {
            warnBanner.textContent = "";
            warnBanner.hidden = true;
          }
        };
        for (const inp of [threshold, reserve, recent]) inp.addEventListener("input", updateCompactionWarnings);
        const autoFitBtn = button(tr("Auto-fit to window", "按窗口自动校准"), guard(async () => {
          const activeWindow = getActiveWindow();
          let cal = null;
          try {
            const res = await post("auto-calibrate-context", {
              session: sid || undefined,
              window_tokens: activeWindow,
              effective_context_pct: liveEffectiveCapPct,
              prebuffer_budget_tokens: syncedBudget,
              apply: false,
            });
            cal = res?.calibration || null;
          } catch {
            cal = null;
          }
          const effWin = Number(cal?.effective_window_tokens || getEffWindow());
          const recReserve = Number(cal?.synced_reserve_tokens || Math.max(2048, Math.min(16384, Math.round(effWin * 0.2))));
          const recRecent = Number(cal?.synced_keep_recent_tokens || Math.max(1024, Math.min(20000, Math.round((effWin - recReserve) * 0.3))));
          threshold.value = "";
          reserve.value = String(recReserve);
          recent.value = String(recRecent);
          updateCompactionWarnings();
          toast(`C99 calibrated for ${effWin.toLocaleString()}-token effective window (Start: Auto, Headroom: ${recReserve.toLocaleString()}, Keep recent: ${recRecent.toLocaleString()}). Click Save to apply.`);
        }), "quiet-btn");
        tuning.append(el("h3", "", tr("When to summarize", "何时压缩")),
          warnBanner,
          card(tr("Start at", "触发阈值"), tr("Tokens in context. Empty: the window, less the headroom",
            "上下文中的 tokens。留空：窗口减去预留空间"), unit(threshold, "tokens")),
          card(tr("Headroom", "预留空间"), tr("Kept free for the model's reply", "为模型回复预留"),
            unit(reserve, "tokens")),
          card(tr("Keep recent", "保留最近"), tr("The newest messages, kept word for word", "最新消息原样保留"),
            unit(recent, "tokens")),
          settingGuide(
            tr("Rolling summary guide & safeguards", "滚动摘要说明与安全边界"),
            tr("Summarizes older turns when active tokens reach Start at (respecting Effective cap), archiving the full original transcript untouched.",
              "当有效上下文达到触发阈值（遵循有效上限）时总结较早对话，并完整归档原始记录。"),
            tr("Start at: Auto (recommended) or >=25% of effective window · Headroom: 1,024–16,384 (Rec: ~20%, never 0) · Keep recent: 1,024–40% of Start at (Rec: ~30%, never 0).",
              "触发阈值：自动（推荐）或 >=有效窗口的 25% · 预留空间：1,024–16,384（推荐约 20%，勿为 0）· 保留最近：1,024 至触发阈值的 40%（推荐约 30%，勿为 0）。"),
            tr("C99 ABI v9 calibration, compaction.threshold() trigger, output reply room, and prefix cache reset frequency.",
              "C99 ABI v9 校准、compaction.threshold() 触发器、回复输出余量与前缀缓存重置频率。"),
            tr("Headroom=0 risks Max tokens cutoffs; Keep recent>=Start at causes compaction loops. Click Auto-fit to window for C99-verified budgets.",
              "预留为 0 易触发 Max tokens 截断；保留最近>=触发阈值会导致循环压缩。点击“按窗口自动校准”可获得 C99 校验预算。"),
          ));
        tuning.hidden = !enabled;
        updateCompactionWarnings();
        const target = select([["defaults", tr("New conversations", "新会话")],
          ...(sid ? [["current", tr("This conversation and new ones", "当前会话及新会话")]] : [])], scope,
        (v) => { scope = v; draw(); });
        target.setAttribute("aria-label", tr("Apply to", "应用于"));
        const save = button(tr("Save", "保存"), guard(async () => {
          const next = { enabled, threshold_tokens: threshold.value.trim() ? Number(threshold.value) : null,
            reserve_tokens: Number(reserve.value), keep_recent_tokens: Number(recent.value) };
          if (overrides.input.value.trim()) next.model_overrides = JSON.parse(overrides.input.value);
          if (current) {
            const result = await api(`/api/sessions/${sid}/config`, { key: "compaction", value: next });
            await post("advanced", { values: { compaction: next } });
            defaults = next;
            if (view.session === sid) setState(result.state);
            window.freehandContextPopover?.refresh(true);
            toast(result.state.busy ? tr("Applies after the current turn", "将在当前轮次结束后生效")
              : tr("Context settings saved", "上下文设置已保存"));
          } else {
            await post("advanced", { values: { compaction: next } });
            defaults = next;
            window.freehandContextPopover?.refresh(true);
            toast(tr("Defaults saved for new conversations", "已保存新会话默认值"));
          }
        }), "ink");
        body.replaceChildren(
          breakdownSlot,
          resourceSlot,
          el("h3", "", tr("Rolling summary settings", "滚动摘要设置")),
          card(tr("Summarize automatically", "自动压缩"), tr("Off: the model manages its own context. On: older "
            + "messages are summarized once the context fills up, and the original is archived.", "关闭：模型自主管理"
            + "上下文。开启：上下文将满时总结较早消息，并归档原文。"), toggle(enabled, (on) => {
            enabled = on; tuning.hidden = !on; updateCompactionWarnings();
          }, tr("Summarize automatically", "自动压缩"))),
          ...(sid ? [card(tr("Apply to", "应用于"), "", target)] : []),
          tuning,
          overrideBox,
          actions("", autoFitBtn, save),
          text(tr("A summary loses detail and costs tokens of its own. A start above the window, less the headroom, "
            + "is capped there.", "摘要会丢失细节，并产生额外用量。超过“窗口减预留”的阈值会被截到该值。")));
      };
      draw();
      renderBreakdown();
      renderResourceCard();
    },
    // Models, as a newcomer meets it: what new conversations will use and whether it works, the connections as
    // rows that open in place (model from a list, effort from three steps, the key pasted where it is missing),
    // and adding one as two steps: pick a service, then sign in or paste its key. Everything else about a
    // connection (protocol, endpoint, gateway, limits) is under its Advanced settings, the full editor.
    async models(body, sid, options = {}) {
      if (modelsView.advanced === "active") {
        modelsView.advanced = (await request("connections")).active;
        if (!active(body)) return;
      }
      if (modelsView.advanced) {
        const back = button(tr("Back to Models", "返回模型"), () => {
          modelsView.advanced = null; panels.models(body, sid, options);
        }, "quiet-btn back-link");
        back.prepend(icon("back"));
        const inner = el("div", "workbench");
        inner.dataset.section = "models";
        body.replaceChildren(back, inner);
        await panels.connections(inner, sid, { ...options, connectionId: modelsView.advanced,
          selected: (id) => { modelsView.advanced = id; options.selected?.(id); } });
        return;
      }
      let data = connectionsCache;
      if (!data) {
        data = await request("connections");
        connectionsCache = data;
      } else {
        // Stale-while-revalidate: draw cached connections in <2ms, refresh quietly only when not editing a form.
        request("connections").then((fresh) => {
          const changed = JSON.stringify(fresh) !== JSON.stringify(connectionsCache);
          connectionsCache = fresh;
          const typing = body.contains(document.activeElement)
            && ["INPUT", "TEXTAREA", "SELECT"].includes(document.activeElement?.tagName);
          if (changed && active(body) && !modelsView.adding && !typing) { data = fresh; draw(); }
        }).catch(() => {});
      }
      if (!active(body)) return;
      body.classList.add("models-simple");
      const localPresets = ["strata", "unsloth", "ollama", "lmstudio", "vllm", "llamacpp"];
      const localIds = [...localPresets, "custom"];
      const ordered = [...data.presets.filter((p) => p.id === "chatgpt"),
        ...data.presets.filter((p) => p.id !== "chatgpt" && !localIds.includes(p.id)),
        ...localIds.map((id) => data.presets.find((p) => p.id === id)).filter(Boolean)];
      // the service a connection is to; none for a gateway, which routes each model where its name says, whatever
      // the endpoint left beside it
      const serviceOf = (p) => p.config.gateway ? null : data.presets.find((x) => x.name === p.name)
        || data.presets.find((x) => x.id !== "custom" && (x.config.api_base || "") === (p.config.api_base || "")
          && x.config.provider === p.config.provider
          && (x.config.auth === "chatgpt") === (p.config.auth === "chatgpt"));
      const mark = (p) => {
        const initial = ((p.name || "?").trim() || "?").slice(0, 1).toUpperCase(), service = serviceOf(p);
        if (p.config.gateway) return brandTile([], initial);
        return service ? serviceTile(service.id, initial) : brandTile([p.config.model || p.default_model], initial);
      };
      // a model as people say it (Claude Opus 5.5), with the gateway's word for where it comes from (acme);
      // the exact ID stays in the tooltip and in what is saved
      const modelOf = (p) => p.config.model || p.default_model || "";
      const nameOf = (id) => id ? [modelLabel(id), modelSource(id)].filter(Boolean).join(" · ") : "";
      const signs = (p) => p.config.provider === "copilot" || p.config.auth === "chatgpt"
        || (serviceOf(p)?.id === "chatgpt");
      const state = (p) => p.credential?.ready ? ["ok", tr("Ready", "可以使用")]
        : signs(p) || p.config.auth === "google" ? ["warn", tr("Needs you to sign in", "需要登录")]
          : ["warn", tr("Needs an API key", "需要 API 密钥")];
      const save = async (p, change, key = null) => {
        await post("connection", { id: p.id, name: p.name, config: { ...p.config, ...change }, key });
        await loadOverview();
        if (!view.session) { view.models = null; drawModel(); }
        data = await request("connections");
        connectionsCache = data;
        if (active(body)) draw();
      };
      const draw = () => {
        const current = data.items.find((p) => p.id === data.active);
        if (modelsView.open === undefined) {
          const first = current?.credential?.ready ? null : (current || null);
          modelsView.open = first ? first.id : null;
          if (!data.items.some((p) => p.credential?.ready)) modelsView.adding = modelsView.adding || "pick";
        }
        const nodes = [];
        // what new conversations use, and whether it works yet
        const hero = el("div", "models-hero");
        if (current) {
          const [tone, said] = state(current);
          const words = el("div", "what");
          const id = modelOf(current), title = el("b", "raw", id ? modelLabel(id) : current.name);
          title.title = id;
          words.append(el("span", "eyebrow", tr("New conversations use", "新会话将使用")), title,
            el("span", `status ${tone}`, [current.name, modelSource(id), said].filter(Boolean).join(" · ")));
          // the model's brand in the large tile: what new conversations use is a model, not a route
          const tile = brandTile([id], ((current.name || "?").trim() || "?").slice(0, 1).toUpperCase());
          tile.classList.add("large");
          hero.append(tile, words);
        } else {
          hero.append(el("div", "what", tr("No model is set up yet. Pick a service below to start.",
            "还没有可用的模型。在下面选择一个服务开始。")));
        }
        nodes.push(hero);
        if (modelsView.adding) nodes.push(...adding());
        else {
          const add = button(tr("Add connection", "添加连接"), () => { modelsView.adding = "pick"; draw(); }, "quiet-btn");
          add.prepend(icon("plus"));
          nodes.push(heading(tr("Your connections", "你的连接"), add));
          for (const p of data.items) nodes.push(...row(p, p.id === data.active));
        }
        body.replaceChildren(...nodes);
      };
      const row = (p, isDefault) => {
        const open = modelsView.open === p.id;
        const line = el("div", "card svc model-conn");
        line.dataset.connection = p.id;
        line.tabIndex = 0;
        line.setAttribute("role", "button");
        line.setAttribute("aria-expanded", String(open));
        const [tone, said] = state(p), what = el("div", "what"), sub = el("span", "svc-line");
        what.append(el("b", "raw", p.name));
        const shown = el("span", "svc-detail", nameOf(modelOf(p)));
        shown.title = modelOf(p);
        sub.append(shown, el("span", `state ${tone}`, said));
        what.append(sub);
        line.append(mark(p), what);
        if (isDefault) {
          const badge = el("span", "svc-default");
          badge.append(icon("check"), el("span", "", tr("Default", "默认")));
          badge.title = tr("New conversations use this connection", "新会话使用这个连接");
          line.append(badge);
        } else {
          const use = button(tr("Make default", "设为默认"), async () => {
            await post("connection", { id: p.id, operation: "activate" });
            await loadOverview();
            data = await request("connections");
            connectionsCache = data;
            if (active(body)) draw();
            toast(tr(`New conversations will use ${p.name}`, `新会话将使用 ${p.name}`));
          });
          use.classList.add("reveal");
          line.append(use);
        }
        const chevron = icon("down");
        chevron.classList.add("chevron");
        line.append(chevron);
        const toggleOpen = (event) => {
          if (event.target.closest("button")) return;
          modelsView.open = open ? null : p.id; modelsView.replacing = false; draw();
        };
        line.addEventListener("click", toggleOpen);
        line.addEventListener("keydown", (event) => {
          if (event.target === line && (event.key === "Enter" || event.key === " ")) {
            event.preventDefault(); toggleOpen(event);
          }
        });
        if (!open) return [line];
        line.classList.add("open");
        return [line, ...details(p, isDefault)];
      };
      const details = (p, isDefault) => {
        const rows = [];
        const sub = (title, detail, ...controls) => { const c = card(title, detail, ...controls);
          c.classList.add("conn-sub"); return c; };
        // the key first when it is missing: nothing else works without it
        const keyRow = () => {
          if (p.config.auth === "none") return sub(tr("Key", "密钥"), tr("Not needed for this service.", "这个服务不需要密钥。"));
          if (p.config.provider === "copilot") {
            return sub("GitHub Copilot", p.credential?.ready
              ? tr("Signed in with your Copilot subscription.", "已用你的 Copilot 订阅登录。")
              : tr("Requires the optional official SDK; uses your Copilot subscription.",
                "需要安装可选的官方 SDK；使用你的 Copilot 订阅。"),
            button(tr("Sign in with GitHub", "使用 GitHub 登录"), () => signIn(() => request("connections")
              .then((d) => { data = d; if (active(body)) draw(); }), "copilot"), "ink"));
          }
          if (signs(p)) {
            if (p.credential?.ready) return sub(tr("ChatGPT", "ChatGPT"), tr("Signed in with your ChatGPT plan.",
              "已用你的 ChatGPT 订阅登录。"));
            return sub(tr("ChatGPT", "ChatGPT"), tr("Sign in with your ChatGPT plan to use it.",
              "用你的 ChatGPT 订阅登录后即可使用。"), button(tr("Sign in with ChatGPT", "使用 ChatGPT 登录"),
              () => signIn(() => request("connections").then((d) => { data = d; if (active(body)) draw(); })), "ink"));
          }
          // Vertex AI: Google's own tools keep the sign-in; there is no key to paste here
          if (p.config.auth === "google") return sub(tr("Google Cloud sign-in", "Google Cloud 登录"),
            p.credential?.ready ? tr("Found on this computer.", "已在本机找到。")
              : tr("Run `gcloud auth application-default login`, and install freehand-ai[vertex].",
                "请运行 `gcloud auth application-default login`，并安装 freehand-ai[vertex]。"));
          const box = textBox("", "password", tr("Paste your API key", "粘贴 API 密钥"));
          box.autocomplete = "new-password";
          box.setAttribute("aria-label", "API key");
          const keep = button(tr("Save key", "保存密钥"), async () => {
            if (!box.value.trim()) { box.focus(); return; }
            await save(p, {}, box.value.trim());
            toast(tr("Key saved", "密钥已保存"));
          }, "ink");
          const where = { environment: tr("From your environment.", "来自环境变量。"),
            saved: tr("Saved on this computer.", "已保存在本机。") }[p.credential?.source];
          if (where && !modelsView.replacing) {
            const change = button(tr("Replace", "更换"), () => { modelsView.replacing = true; draw(); });
            return sub(tr("API key", "API 密钥"), where, change);
          }
          const r = sub(tr("API key", "API 密钥"), where || tr("Paste the key from your account with this service.",
            "粘贴你在这个服务上的账户密钥。"), box, keep);
          r.classList.add("key-entry");
          box.addEventListener("keydown", (event) => { if (event.key === "Enter") keep.click(); });
          if (!where) setTimeout(() => box.isConnected && box.focus());
          return r;
        };
        let editingKey = false;
        const keyCard = keyRow();
        keyCard.addEventListener("input", () => { editingKey = true; checkCard.updateCheck(); });
        rows.push(keyCard);
        // the model, from what the service lists; any other ID can still be typed
        const currentModel = p.config.model || "";
        let listed = connectionChecks.get(p.id)?.models;
        const picker = select([], "");
        picker.setAttribute("aria-label", tr("Model", "模型"));
        const fillPicker = () => {
          const names = [...new Set([currentModel, ...(p.models || listed || [])].filter(Boolean))];
          picker.replaceChildren();
          const option = (value, label) => { const o = el("option", "", label); o.value = value; o.title = value;
            picker.append(o); };
          const fallback = p.default_model ? nameOf(p.default_model) : "";
          option("", fallback ? tr(`Service default (${fallback})`, `服务默认（${fallback}）`)
            : tr("Service default", "服务默认"));
          names.forEach((n) => option(n, nameOf(n)));
          option("\u0000other", tr("Other model…", "其他模型…"));
          picker.value = currentModel;
        };
        fillPicker();
        const custom = textBox(currentModel, "text", tr("Model ID", "模型 ID"));
        custom.setAttribute("aria-label", tr("Model ID", "模型 ID"));
        custom.hidden = true;
        const choose = async (model) => {
          await save(p, { model });
          if (model && modelsView.pendingDefault === p.id) {
            modelsView.pendingDefault = null;
            await post("connection", { id: p.id, operation: "activate" });
            await loadOverview();
            if (!view.session) { view.models = null; drawModel(); }
            data = await request("connections");
            if (active(body)) draw();
            toast(tr(`New conversations will use ${modelLabel(model)}; another can be chosen here`,
              `新会话将使用 ${modelLabel(model)}，可在这里更换`));
          } else toast(tr("Model saved", "模型已保存"));
        };
        picker.addEventListener("change", guard(async () => {
          if (picker.value === "\u0000other") { custom.hidden = false; custom.focus(); return; }
          await choose(picker.value || null);
        }));
        custom.addEventListener("change", guard(async () => {
          if (custom.value.trim() === currentModel) return;
          await choose(custom.value.trim() || null);
        }));
        const modelCard = sub(tr("Model", "模型"), "", picker, custom);
        const modelDetail = el("span");
        modelCard.querySelector(".what").append(modelDetail);
        rows.push(modelCard);
        // Models: the list this connection's pickers offer. Saved names and names the last check found are shown
        // (plus names typed below); ticking only edits a per-connection draft, so nothing is fetched or redrawn.
        const modelsCard = sub(tr("Model list", "模型列表"), "");
        modelsCard.classList.add("model-list-card");
        const modelStatus = el("span", "model-list-status");
        modelStatus.setAttribute("role", "status");
        modelsCard.querySelector(".what").append(modelStatus);
        const modelFilter = textBox("", "search", tr("Filter models", "筛选模型"));
        modelFilter.setAttribute("aria-label", tr("Filter models", "筛选模型"));
        modelFilter.hidden = true;
        const addBox = textBox("", "text", tr("Add model ID", "添加模型 ID"));
        addBox.setAttribute("aria-label", tr("Add model ID", "添加模型 ID"));
        const checklist = el("div", "model-checklist");
        const modelListDraft = () => {
          let draft = modelListDrafts.get(p.id);
          if (!draft) {
            draft = { checked: new Set(p.models || []), added: [] };
            modelListDrafts.set(p.id, draft);
          }
          return draft;
        };
        // the candidates in the checklist's own order (default, saved, discovered, typed), independent of the
        // filter: saving and the limit checks use the same order the rows are shown in
        const candidateNames = () => [...new Set([...(currentModel ? [currentModel] : []), ...(p.models || []),
          ...(listed || []), ...(modelListDrafts.get(p.id)?.added || [])])];
        const saveList = button(tr("Save list", "保存列表"), async () => {
          const draft = modelListDrafts.get(p.id);
          const checked = draft ? draft.checked : new Set(p.models || []);
          const names = candidateNames().filter((name) => name === currentModel || checked.has(name));
          await post("connection", { operation: "models", id: p.id, models: names });
          await loadOverview();
          view.models = null;              // the composer's next open starts from the new list, not the old one
          if (!view.session) drawModel();
          data = await request("connections");
          connectionsCache = data;
          modelListDrafts.delete(p.id);
          if (active(body)) draw();
          toast(tr("Model list saved", "模型列表已保存"));
        }, "ink");
        const useService = button(tr("Use the service's list", "使用服务列表"), async () => {
          await post("connection", { operation: "models", id: p.id, models: [] });
          await loadOverview();
          view.models = null;
          if (!view.session) drawModel();
          data = await request("connections");
          connectionsCache = data;
          modelListDrafts.delete(p.id);
          if (active(body)) draw();
          toast(tr("Saved list removed; pickers ask the service again",
            "已移除保存列表；选择器将重新询问服务"));
        });
        const updateSaveButton = () => {
          const draft = modelListDrafts.get(p.id);
          const checked = draft ? draft.checked : new Set(p.models || []);
          const names = candidateNames().filter((name) => name === currentModel || checked.has(name));
          let reason = "";
          if (!names.length) {
            reason = tr("Tick the models to offer — up to 1000.",
              "勾选要提供的模型 —— 最多 1000 个。");
          } else if (names.length > 1000) {
            reason = tr(`At most 1000 models; ${names.length} are ticked.`,
              `最多 1000 个模型；已勾选 ${names.length} 个。`);
          } else if (names.some((name) => name.length > 1000)) {
            reason = tr("Each model ID is at most 1000 characters.", "每个模型 ID 最多 1000 个字符。");
          } else if (JSON.stringify(names).length > 100000) {
            reason = tr("The list is too large to save.", "列表过大，无法保存。");
          }
          saveList.disabled = Boolean(reason);
          saveList.title = reason;
          // button() re-enables its node after a run, so this must run on every draw, not before a click
          useService.disabled = !p.models?.length;
          useService.title = p.models?.length ? ""
            : tr("No saved list to remove", "没有可移除的已保存列表");
        };
        const drawModelsList = () => {
          const discovered = new Set(listed || []);
          const saved = new Set(p.models || []);
          const draft = modelListDrafts.get(p.id);
          const typed = draft ? [...draft.added] : [];
          const all = candidateNames();
          const query = modelFilter.value.trim().toLowerCase();
          // a check that finishes while the person ticks must not drop their place
          const focusedName = checklist.contains(document.activeElement)
            ? document.activeElement.closest(".model-checklist-row")?.querySelector("input")?.dataset.name : null;
          const checklistScroll = checklist.scrollTop;
          checklist.replaceChildren();
          for (const name of all.filter((n) => !query || n.toLowerCase().includes(query))) {
            const row = el("label", "model-checklist-row");
            const box = el("input");
            box.type = "checkbox";
            box.dataset.name = name;
            const isDefault = name === currentModel;
            box.checked = isDefault || (draft ? draft.checked.has(name) : saved.has(name));
            box.disabled = isDefault;    // the composer shows the in-use model only when the list has it
            box.addEventListener("change", () => {
              const d = modelListDraft();
              if (box.checked) d.checked.add(name); else d.checked.delete(name);
              updateSaveButton();
            });
            row.append(box, el("span", "model-checklist-name", name));
            if (saved.has(name)) row.append(el("span", "model-checklist-mark", tr("saved", "已保存")));
            if (listed && !discovered.has(name) && !typed.includes(name)) {
              row.append(el("span", "model-checklist-mark", tr("not listed by the service", "服务未列出")));
            }
            checklist.append(row);
          }
          if (focusedName) {
            [...checklist.querySelectorAll(".model-checklist-row input")]
              .find((b) => b.dataset.name === focusedName)?.focus();
            checklist.scrollTop = checklistScroll;
          }
          modelFilter.hidden = all.length <= 10;
          modelStatus.textContent = saved.size
            ? tr(`Saved list: ${saved.size} models — pickers use it without asking the service`,
              `已保存列表：${saved.size} 个模型 —— 选择器无需询问服务即可使用`)
            : tr("No saved list — pickers ask the service", "没有已保存列表 —— 选择器会询问服务");
          updateSaveButton();
        };
        const addName = button(tr("Add", "添加"), () => {
          const name = addBox.value.trim();
          if (!name) return;
          const draft = modelListDraft();
          if (!draft.added.includes(name)) { draft.added.push(name); draft.checked.add(name); }
          addBox.value = "";
          drawModelsList();
        });
        modelFilter.addEventListener("input", drawModelsList);
        addBox.addEventListener("keydown", (event) => {
          if (event.key === "Enter") { event.preventDefault(); addName.click(); }
        });
        const modelTools = el("div", "model-list-tools");
        modelTools.append(modelFilter, addBox, addName, saveList, useService);
        modelsCard.append(modelTools, checklist);
        drawModelsList();
        const updateModels = (check) => {
          listed = check?.models;
          const selected = picker.value;
          fillPicker();
          if ([...picker.options].some((o) => o.value === selected)) picker.value = selected;
          const offered = p.models?.length ? p.models : listed;
          const detail = modelsView.pendingDefault === p.id && !offered?.length
            ? tr("Choose a model to start using this connection.", "选择一个模型后即可开始使用这个连接。")
            : check?.pending ? tr("Loading the models this service offers…", "正在读取这个服务提供的模型…")
              : !offered?.length
                ? tr("Choose Other model to type a model ID.", "可选“其他模型…”手动填写模型 ID。")
                : tr("Pick one, or choose Other model to type one.", "选择一个，或选“其他模型…”手动填写。");
          modelDetail.textContent = detail;
          if (offered?.length && modelsView.pendingDefault === p.id && !p.config.model && selected !== "\u0000other") {
            guard(() => choose(offered[0]))();
          }
          if (!check?.pending) drawModelsList();   // a pending re-check must not rebuild under a ticking finger
        };
        const checkCard = connectionCheckCard(p.id, sid, () => !editingKey, updateModels);
        checkCard.classList.add("conn-sub");
        rows.push(checkCard);
        rows.push(modelsCard);
        if (p.credential?.ready && !connectionChecks.has(p.id)) checkConnection(p.id, sid);
        // effort in three steps, with the model's own default first
        const efforts = [["", tr("Default", "默认")], ["low", tr("Low", "低")], ["medium", tr("Medium", "中")],
          ["high", tr("High", "高")]];
        const effortNow = p.config.reasoning_effort || "";
        if (effortNow && !efforts.some(([v]) => v === effortNow)) efforts.push([effortNow, effortNow]);
        rows.push(sub(tr("Thinking", "思考强度"), tr("How hard the model thinks before it answers.",
          "模型回答前思考的深度。"), seg(efforts, effortNow, guard(async (v) => {
          await save(p, { reasoning_effort: v || null });
          toast(tr("Saved", "已保存"));
        }))));
        const more = el("div", "card conn-sub conn-links");
        const advanced = button(tr("Advanced settings", "高级设置"), () => {
          modelsView.advanced = p.id; panels.models(body, sid, options);
        }, "quiet-btn");
        more.append(advanced);
        if (!isDefault) {
          more.append(button(tr("Delete connection", "删除连接"), async () => {
            if (!await danger(tr("Delete connection?", "删除连接？"), tr(
              "Only this saved connection is removed. Existing conversations and saved keys are kept.",
              "仅删除此连接配置；已有会话和已保存的密钥会保留。"), tr("Delete connection", "删除连接"))) return;
            await post("connection", { operation: "delete", id: p.id, confirm: true });
            data = await request("connections");
            if (active(body)) draw();
          }, "quiet-btn danger"));
        }
        rows.push(more);
        return rows;
      };
      // adding a connection: the service first, then how to reach it
      const adding = () => {
        const nodes = [];
        const cancel = data.items.length ? button(tr("Cancel", "取消"), () => { modelsView.adding = null; draw(); },
          "quiet-btn") : null;
        if (modelsView.adding === "pick") {
          nodes.push(heading(tr("Add a connection", "添加连接"), ...(cancel ? [cancel] : [])),
            text(tr("Choose the service you have an account with.", "选择你有账户的服务。")));
          const grid = el("div", "service-grid");
          for (const preset of ordered) {
            const tile = el("button", "service-tile");
            tile.type = "button";
            tile.dataset.service = preset.id;
            const hint = preset.id === "copilot" ? tr("Your Copilot subscription, official SDK", "Copilot 订阅，官方 SDK")
              : preset.id === "chatgpt" ? tr("Your ChatGPT plan, no key", "用 ChatGPT 订阅，无需密钥")
              : preset.id === "unsloth" || preset.id === "strata"
                ? tr("Runs on this computer · API key", "在本机运行 · API 密钥")
              : localPresets.includes(preset.id) ? tr("Runs on this computer", "在本机运行")
                : preset.id === "custom" ? tr("Any compatible endpoint", "任意兼容接口")
                  : preset.config.auth === "google" ? tr("Google Cloud sign-in, no key", "Google Cloud 登录，无需密钥")
                    : tr("API key", "API 密钥");
            const words = el("span", "words");
            words.append(el("b", "", preset.id === "chatgpt" ? "ChatGPT" : preset.name.replace(/ \(local\)$/, "")),
              el("span", "", hint));
            tile.append(preset.id === "custom" ? brandTile([], preset.name.slice(0, 1))
              : serviceTile(preset.id, preset.name.slice(0, 1)), words);
            tile.addEventListener("click", () => { modelsView.adding = preset.id; draw(); });
            grid.append(tile);
          }
          nodes.push(grid);
          return nodes;
        }
        const preset = data.presets.find((p) => p.id === modelsView.adding);
        if (!preset) { modelsView.adding = "pick"; return adding(); }
        const back = button(tr("Other services", "选择其他服务"), () => { modelsView.adding = "pick"; draw(); },
          "quiet-btn back-link");
        back.prepend(icon("back"));
        const name = preset.id === "chatgpt" ? "ChatGPT" : preset.id === "custom" ? "" : preset.name;
        nodes.push(back, heading(tr(`Connect ${name || "a compatible service"}`,
          `连接 ${name || "兼容服务"}`), ...(cancel ? [cancel] : [])));
        const rows = [];
        const config = { ...preset.config };
        const fieldsOf = {};
        const named = textBox(name, "text", tr("e.g. Work gateway", "例如：工作网关"));
        named.setAttribute("aria-label", tr("Name", "名称"));
        if (preset.id === "custom") {
          rows.push(card(tr("Name", "名称"), tr("How it is listed here.", "在列表中显示的名称。"), named));
          fieldsOf.api_base = textBox("", "url", "https://…/v1");
          fieldsOf.api_base.setAttribute("aria-label", tr("Address", "地址"));
          rows.push(card(tr("Address", "地址"), tr("The service's API address, usually ending in /v1.",
            "服务的 API 地址，通常以 /v1 结尾。"), fieldsOf.api_base));
          const speaks = seg([["openai-chat", tr("OpenAI compatible", "OpenAI 兼容")], ["anthropic", "Anthropic"]],
            config.provider, (v) => {
              config.provider = v;
              speaks.querySelectorAll("button").forEach((b) => b.classList.toggle("on", b.dataset.value === v));
            });
          speaks.querySelectorAll("button").forEach((b, i) => { b.dataset.value = ["openai-chat", "anthropic"][i]; });
          rows.push(card(tr("Speaks", "接口类型"), "", speaks));
        } else if (config.auth === "none" || localPresets.includes(preset.id)) {
          fieldsOf.api_base = textBox(config.api_base || "", "url", "http://127.0.0.1…");
          fieldsOf.api_base.setAttribute("aria-label", tr("Address", "地址"));
          rows.push(card(tr("Address", "地址"), tr("Where it runs on this computer.", "它在本机运行的地址。"),
            fieldsOf.api_base));
        }
        // what a service's address leaves open (Amazon Bedrock's region, an Azure resource), and the name Azure
        // calls a model by: asked here and filled in when the connection is added
        const placeNames = { region: [tr("Region", "区域"), tr("Where your account's models are enabled, like us-east-1.",
          "账户中模型已启用的区域，例如 us-east-1。")], resource: [tr("Resource", "资源名"),
          tr("Your resource's name, as it appears in its endpoint address.", "资源名称，即端点地址中的那一段。")],
          project: [tr("Project", "项目"), tr("Your Google Cloud project's ID, as `gcloud config get project` shows it.",
            "Google Cloud 项目 ID，即 `gcloud config get project` 显示的值。")] };
        const places = Object.entries(preset.places || {}).map(([place, spec]) => {
          const [title, hint] = placeNames[place] || [place, ""];
          const box = textBox(spec.value || "", "text", { region: "us-east-1", project: "my-project" }[place]
            || "my-resource");
          box.setAttribute("aria-label", title);
          rows.push(card(title, hint, box));
          return { place, spec, title, box };
        });
        const deployment = preset.deployment ? textBox(config.model || "", "text", config.model || "") : null;
        if (deployment) {
          deployment.setAttribute("aria-label", tr("Deployment", "部署名"));
          rows.push(card(tr("Deployment", "部署名"), tr("The name the model was given when it was deployed.",
            "部署模型时为它起的名称。"), deployment));
        }
        const key = textBox("", "password", tr("Paste your API key", "粘贴 API 密钥"));
        key.autocomplete = "new-password";
        key.setAttribute("aria-label", "API key");
        if (config.auth === "api_key") {
          const known = data.items.find((p) => p.config.api_key_env && p.config.api_key_env === config.api_key_env
            && p.credential?.ready);
          rows.push(card(tr("API key", "API 密钥"), known ? tr("Already on this computer; leave empty to use it.",
            "本机已有这个服务的密钥，留空即可使用。") : tr(`From your ${name || "service"} account.`,
            `在你的 ${name || "服务"} 账户中获取。`), key));
        }
        // Vertex AI: no key; requests are signed with the Google Cloud sign-in Google's own tools keep
        if (config.auth === "google") rows.push(card(tr("Google Cloud sign-in", "Google Cloud 登录"),
          preset.signin || tr("Found on this computer; requests are signed with it.", "已在本机找到，请求将用它签名。")));
        let asDefault = true;
        rows.push(card(tr("Use for new conversations", "用于新会话"), "", toggle(true, (on) => { asDefault = on; },
          tr("Use for new conversations", "用于新会话"))));
        const errorNote = el("p", "lede warn");
        errorNote.hidden = true;
        nodes.push(...rows, errorNote);
        const unique = (n) => {
          const taken = new Set(data.items.map((p) => p.name));
          if (!taken.has(n)) return n;
          for (let i = 2; ; i++) if (!taken.has(`${n} ${i}`)) return `${n} ${i}`;
        };
        const create = async () => {
          errorNote.hidden = true;
          errorNote.textContent = "";
          try {
            for (const [k, node] of Object.entries(fieldsOf)) config[k] = node.value.trim() || config[k] || null;
            if (places.length) {
              let address = preset.address;
              for (const { place, spec, title, box } of places) {
                const value = box.value.trim();
                if (!new RegExp(`^(?:${spec.pattern})$`).test(value)) throw new Error(tr(`Enter ${spec.what}.`,
                  `请填写有效的${title}。`));
                address = address.replace(`{${place}}`, value);
              }
              config.api_base = address;
            }
            if (deployment) {
              if (!deployment.value.trim()) throw new Error(tr("Enter the deployment's name.", "请填写部署名。"));
              config.model = deployment.value.trim();
            }
            if (preset.id === "custom" && !config.api_base) throw new Error(tr("Enter the service's address.",
              "请填写服务地址。"));
            if (preset.id === "custom") config.auth = key.value.trim() ? "api_key" : "none";
            // a connection to this service that never worked (a new install's own) is finished, not doubled
            const unfinished = preset.id !== "custom" && data.items.find((p) => serviceOf(p)?.id === preset.id
              && !p.credential?.ready);
            // a local server or a custom endpoint has no model anyone could name in advance: it is saved first, and
            // made the default once a model is chosen from what it lists
            const later = asDefault && !config.model && [...localPresets, "custom"].includes(preset.id);
            const result = await post("connection", unfinished
              ? { id: unfinished.id, name: unfinished.name, config: { ...unfinished.config, ...config },
                key: key.value.trim() || null, default: asDefault && !later }
              : { name: unique(named.value.trim() || name || "Custom"), config, key: key.value.trim() || null,
                default: asDefault && !later });
            if (later) modelsView.pendingDefault = result?.id;
            await loadOverview();
            if (!view.session) { view.models = null; drawModel(); }
            data = await request("connections");
            connectionsCache = data;
            modelsView.adding = null;
            modelsView.open = result?.id || null;
            if (active(body)) draw();
            toast(tr("Connection added", "连接已添加"));
          } catch (err) {
            errorNote.textContent = err?.message || String(err);
            errorNote.hidden = false;
            throw err;
          }
        };
        if (preset.id === "copilot") {
          const ready = data.items.some((p) => p.config.provider === "copilot" && p.credential?.ready);
          nodes.push(actions(tr("Authorize with a GitHub device code. Requires freehand-ai[copilot].",
            "通过 GitHub 设备码授权。需要安装 freehand-ai[copilot]。"),
          button(ready ? tr("Add", "添加") : tr("Sign in with GitHub", "使用 GitHub 登录"),
            () => ready ? create() : signIn(create, "copilot"), "ink")));
        } else if (preset.id === "chatgpt") {
          const ready = data.items.some((p) => serviceOf(p)?.id === "chatgpt" && p.credential?.ready);
          nodes.push(actions(tr("Opens ChatGPT in your browser to sign in.", "将在浏览器中打开 ChatGPT 登录。"),
            button(ready ? tr("Add", "添加") : tr("Sign in with ChatGPT", "使用 ChatGPT 登录"),
              () => ready ? create() : signIn(create), "ink")));
        } else nodes.push(actions("", button(tr("Add connection", "添加连接"), create, "ink")));
        return nodes;
      };
      // SDK startup can take time on first use; keep polling until the device code is ready.
      const signIn = async (then, service = "chatgpt", agreed = false) => {
        let { signin } = await api("/api/login", agreed ? { service, allow_plaintext: true } : { service });
        if (signin?.consent) {
          // Copilot's runtime runs with its keychain off: the person agrees to a credential file before any device
          // code is issued, instead of authorizing on GitHub and being refused afterwards.
          const ask = el("div", "card signin-consent", tr("Freehand runs the official Copilot runtime with its "
            + "system keychain turned off, so your GitHub sign-in is kept in a file under "
            + `${signin.consent} instead of the keychain.`,
            "Freehand 运行官方 Copilot 运行时时关闭了系统钥匙串，因此你的 GitHub 登录信息会保存在 "
            + `${signin.consent} 下的文件中，而不是钥匙串里。`));
          ask.setAttribute("role", "group");
          ask.append(actions("", button(tr("Cancel", "取消"), () => ask.remove()),
            button(tr("Continue", "继续"), () => { ask.remove(); return signIn(then, service, true); }, "ink")));
          body.querySelector(".signin-consent")?.remove();
          body.prepend(ask);
          return;
        }
        let opened = false;
        const notice = el("div", "card", tr("Starting sign-in…", "正在启动登录…"));
        notice.setAttribute("role", "status");
        body.prepend(notice);
        try {
          for (let i = 0; i < 400 && active(body); i++) {
            if (signin?.error) throw new Error(signin.error);
            if (signin?.url && !opened) {
              opened = true;
              window.open(signin.url, "_blank", "noopener");
              const link = el("a", "", tr("Open sign-in page", "打开登录页面"));
              link.href = signin.url; link.target = "_blank"; link.rel = "noopener noreferrer";
              notice.replaceChildren(text(signin.code
                ? tr(`Enter code ${signin.code} on GitHub.`, `在 GitHub 上输入设备码 ${signin.code}。`)
                : tr("Finish signing in in your browser.", "请在浏览器中完成登录。")), link);
            }
            if (signin?.done) { await then(); return; }
            await new Promise((r) => setTimeout(r, 1500));
            const next = await api(withCwd("/api/settings")).catch(() => null);
            if (next?.signin) signin = next.signin;
          }
          if (active(body)) throw new Error(tr("Sign-in timed out. Try again.", "登录超时，请重试。"));
        } finally { notice.remove(); }
      };
      draw();
    },
    // how commands and requests behave, whatever the model: folded at the foot of General
    async limits(body) {
      const data = await request("advanced");
      if (!active(body)) return;
      const values = data.values, nodes = {};
      const defaults = { request_max_retries: 4, stream_max_retries: 5, stream_idle_timeout_ms: 300000 };
      const number = (key, title, detail, word = "") => {
        const node = textBox(values[key] ?? defaults[key] ?? "", "number", "");
        node.setAttribute("aria-label", title);
        nodes[key] = node;
        return card(title, detail, word ? unit(node, word) : node);
      };
      let network = values.unbounded_connection_retries ?? true;
      const policy = field(tr("Shell environment policy", "Shell 环境策略"), values.shell_environment_policy
        ? JSON.stringify(values.shell_environment_policy, null, 2) : "", "textarea");
      policy.input.setAttribute("aria-label", tr("Shell environment policy", "Shell 环境策略"));
      policy.wrap.querySelector("span").append(el("small", "", tr("Which variables commands see (JSON)",
        "命令可以读取哪些环境变量（JSON）")));
      const save = button(tr("Save", "保存"), async () => {
        const next = { unbounded_connection_retries: network };
        for (const [key, node] of Object.entries(nodes)) next[key] = node.value.trim() ? Number(node.value) : null;
        const typed = policy.input.value.trim();
        try { next.shell_environment_policy = typed ? JSON.parse(typed) : null; }
        catch { throw new Error(tr("The shell environment policy must be JSON.", "Shell 环境策略必须是 JSON。")); }
        await post("advanced", { values: next });
        toast(tr("Saved for new conversations", "已保存，新会话生效"));
      }, "ink");
      body.replaceChildren(disclosure(tr("Commands and network", "命令与网络"),
        number("bash_timeout_s", tr("Command timeout", "命令超时"), tr("How long one shell command may run",
          "单条 shell 命令的最长运行时间"), "s"),
        number("request_max_retries", tr("Request retries", "请求重试"), tr("When a request fails", "请求失败时")),
        number("stream_max_retries", tr("Reconnects", "重连次数"), tr("When a reply's stream breaks", "回复流中断时")),
        number("stream_idle_timeout_ms", tr("Silence before reconnecting", "重连前的静默时长"), "", "ms"),
        number("retry_budget_s", tr("Retry wait budget", "累计重试等待上限"), tr("Optional; excludes request time",
          "可选；不含请求本身的耗时"), "s"),
        card(tr("Wait for the network", "等待网络恢复"), tr("Keep retrying while the connection is down",
          "断网时持续重试"), toggle(network, (on) => { network = on; }, tr("Wait for the network", "等待网络恢复"))),
        policy.wrap,
        actions(tr("New conversations use these.", "新会话使用这些设置。"), save)));
    },
    async connections(body, sid, options = {}) {
      let data = connectionsCache;
      if (!data) {
        data = await request("connections");
        connectionsCache = data;
      } else {
        // Stale-while-revalidate: draw cached connections in <2ms, refresh quietly only when not dirty.
        request("connections").then((fresh) => {
          const changed = JSON.stringify(fresh) !== JSON.stringify(connectionsCache);
          connectionsCache = fresh;
          if (changed && active(body) && !dirty && selected) {
            data = fresh;
            const nextSelected = data.items.find((p) => p.id === selected.id)
              || data.items.find((p) => p.id === data.active);
            if (nextSelected) redraw(nextSelected);
          }
        }).catch(() => {});
      }
      if (!active(body)) return;
      let selected = data.items.find((p) => p.id === options.connectionId)
        || data.items.find((p) => p.id === data.active);
      let dirty = false;
      const discard = async () => !dirty || await confirmDialog(tr("Discard unsaved changes?", "放弃未保存的修改？"),
        tr("The saved connection will not change.", "不会修改已保存的连接。"), tr("Discard changes", "放弃修改"));
      const reload = async (id) => {
        options.selected?.(id);
        if (options.saved) await options.saved();
        else {
          data = await request("connections");
          connectionsCache = data;
          if (active(body)) await redraw(data.items.find((p) => p.id === id)
            || data.items.find((p) => p.id === data.active));
        }
      };
      // what a row says under its name: the model, then whether it can be used yet
      const status = (p) => {
        const source = p.credential?.source, signs = p.config.auth === "chatgpt" || p.config.provider === "copilot";
        const said = { environment: tr("Key from environment", "密钥来自环境变量"), saved: tr("Key saved", "密钥已保存"),
          "sign-in": tr("Signed in", "已登录"), none: tr("No key needed", "无需密钥") }[source];
        return [p.config.model || p.default_model || tr("Service default", "服务默认"),
          said || (signs ? tr("Sign in below", "请在下方登录") : tr("Needs a key", "需要密钥")), !said];
      };
      // a connection's mark: its service's brand, or for a gateway or a custom endpoint the brand of its model
      const brands = (p) => {
        const preset = data.presets.find((x) => x.id === p.preset || x.name === p.name);
        return [preset && serviceBrand(preset.id), p.config?.model || p.default_model];
      };
      const redraw = async (profile) => {
        selected = profile; dirty = false;
        options.selected?.(profile.id);
        body.classList.add("connections-panel");
        // Every saved connection in sight, one row each: which is the default and which still needs a key is read
        // at a glance, and the one being edited is the one lit.
        const list = el("div", "connection-list");
        list.setAttribute("role", "list");
        list.setAttribute("aria-label", "Saved connections");
        const pick = async (p) => {
          if (p.id === selected.id) return;
          if (await discard()) await redraw(p);
        };
        const rowOf = (p) => {
          const row = el("div", "card svc connection-row");
          row.setAttribute("role", "listitem");
          row.dataset.connection = p.id || "";
          const isDefault = p.id && p.id === data.active, editing = p === profile || (p.id && p.id === profile.id);
          if (isDefault) row.classList.add("svc-current");
          if (editing) { row.classList.add("selected"); row.setAttribute("aria-current", "true"); }
          const tile = brandTile(brands(p), ((p.name || "+").trim() || "+").slice(0, 1).toUpperCase());
          const what = el("div", "what");
          // a name the person gave is theirs: "Gateway" stays Gateway in Chinese too
          what.append(el("b", p.name ? "raw" : "", p.name || tr("New connection", "新连接")));
          if (p.id) {
            const [model, state, missing] = status(p);
            const line = el("span", "svc-line");
            line.append(el("span", "svc-detail mono", model), el("span", missing ? "state warn" : "state", state));
            what.append(line);
          } else what.append(el("span", "", tr("Not saved yet", "尚未保存")));
          row.append(tile, what);
          if (isDefault) {
            const badge = el("span", "svc-default");
            badge.append(icon("check"), el("span", "", tr("Default", "默认")));
            badge.title = tr("New conversations use this connection", "新会话使用这个连接");
            row.append(badge);
          } else if (p.id) {
            const makeDefault = button(tr("Make default", "设为默认"), async () => {
              if (dirty) throw new Error(tr("Save or cancel your changes first.", "请先保存或取消修改。"));
              await post("connection", { id: p.id, operation: "activate" });
              await loadOverview();
              await reload(p.id);
              toast(tr(`New conversations will use ${p.name}`, `新会话将使用 ${p.name}`));
            });
            makeDefault.classList.add("reveal");
            row.append(makeDefault);
          }
          if (p.id && !editing) {
            row.tabIndex = 0;
            row.title = tr("Edit this connection", "编辑这个连接");
            row.addEventListener("click", guard(async (event) => {
              if (!event.target.closest("button")) await pick(p);
            }));
            row.addEventListener("keydown", guard(async (event) => {
              if (event.target === row && (event.key === "Enter" || event.key === " ")) {
                event.preventDefault(); await pick(p);
              }
            }));
          }
          return row;
        };
        for (const p of data.items) list.append(rowOf(p));
        if (!profile.id) list.append(rowOf(profile));
        const add = button(tr("Add connection", "添加连接"), async () => {
          if (!await discard()) return;
          const preset = data.presets[0];
          await redraw({ name: "", config: { ...preset.config }, preset: preset.id });
        }, "quiet-btn");
        add.prepend(icon("plus"));
        add.disabled = !profile.id;
        const editor = el("div", "connection-editor");
        const title = profile.id ? tr(`Edit ${profile.name}`, `编辑 ${profile.name}`)
          : tr("New connection", "新连接");
        body.replaceChildren(heading(tr("Connections", "连接"), add), list, heading(title), editor);
        const footer = [];
        if (profile.id && profile.id !== data.active) footer.push(button(tr("Delete connection", "删除连接"),
          async () => {
            if (!await danger(tr("Delete connection?", "删除连接？"), tr(
              "Only this saved connection is removed. Existing conversations and saved keys are kept.",
              "仅删除此连接配置；已有会话和已保存的密钥会保留。"), tr("Delete connection", "删除连接"))) return;
            await post("connection", { operation: "delete", id: profile.id, confirm: true });
            await reload(data.active);
          }, "danger quiet-btn delete"));
        footer.push(button(profile.id ? tr("Cancel changes", "取消修改") : tr("Cancel", "取消"), async () => {
          if (await discard()) await redraw(data.items.find((p) => p.id === (profile.id || data.active)));
        }));
        await panels.modelConfiguration(editor, true, { ...options, connection: profile, footer,
          presets: profile.id ? null : data.presets, pickPreset: async (id) => {
            const preset = data.presets.find((p) => p.id === id);
            if (!await discard()) return false;
            await redraw({ name: preset.id === "custom" ? "" : preset.name, config: { ...preset.config },
              preset: preset.id });
            return true;
          },
          isDefault: profile.id === data.active, saved: async (result) => {
            dirty = false;
            await reload(result?.id || profile.id);
          } });
        if (!active(editor)) return;
        editor.addEventListener("input", () => { dirty = true; });
        editor.addEventListener("change", () => { dirty = true; });
        editor.addEventListener("click", (event) => {
          if (event.target.closest('[role="switch"]')) dirty = true;
        });
      };
      await redraw(selected);
    },
    async modelConfiguration(body, modelOnly, options = {}) {
      const data = await request("advanced");
      if (!active(body)) return;
      const profile = options.connection;
      const values = profile ? profile.config : data.values;
      const profileName = textBox(profile?.name || "", "text", tr("e.g. Work gateway", "例如：工作网关"));
      profileName.setAttribute("aria-label", "Connection name");
      let makeDefault = false, removeKey = false;
      const protocols = { "openai-responses": "OpenAI Responses", "openai-chat": "OpenAI Chat Completions",
        anthropic: "Anthropic Messages", copilot: "GitHub Copilot (official SDK)" };
      const provider = select(data.providers.map((p) => [p, protocols[p] || p]), values.provider || "openai-responses");
      provider.setAttribute("aria-label", "Protocol");
      const authentication = select([["auto", tr("Automatic", "自动")], ["api_key", tr("API key", "API 密钥")],
        ["chatgpt", tr("ChatGPT sign-in", "ChatGPT 登录")], ["google", tr("Google Cloud sign-in", "Google Cloud 登录")],
        ["none", tr("No authentication", "无需认证")]],
      values.auth || "auto");
      authentication.setAttribute("aria-label", "Authentication");
      const fields = {};
      const numbers = new Set(["bash_timeout_s", "retry_budget_s", "request_max_retries", "stream_max_retries",
        "stream_idle_timeout_ms", "context_window", "max_output_tokens"]);
      const defaults = { request_max_retries: 4, stream_max_retries: 5, stream_idle_timeout_ms: 300000 };
      let network = values.unbounded_connection_retries ?? true;
      const entry = (key, title, detail, placeholder = "", word = "") => {
        const node = textBox(values[key] ?? defaults[key] ?? "", numbers.has(key) ? "number" : "text", placeholder);
        node.setAttribute("aria-label", title);
        fields[key] = node;
        return card(title, detail, word ? unit(node, word) : node);
      };
      const ready = profile?.credential?.ready;
      const key = textBox("", "password", profile && !ready ? tr("Paste your API key", "粘贴 API 密钥")
        : tr("Leave empty to keep the saved key", "留空保留已保存的密钥"));
      key.autocomplete = "new-password";
      key.setAttribute("aria-label", profile ? "API key" : "Endpoint key");
      const jsonField = (name, title, detail) => {
        const f = field(title, values[name] ? JSON.stringify(values[name], null, 2) : "", "textarea");
        f.input.setAttribute("aria-label", title);
        f.wrap.querySelector("span").append(el("small", "", detail));
        fields[name] = f.input;
        return f.wrap;
      };
      const signInHint = text(tr("Use Continue with ChatGPT in Accounts and keys below to sign in. "
        + "Signing in and choosing a default connection are separate steps.",
      "请使用下方“账号和密钥”中的“使用 ChatGPT 继续”完成登录；登录与选择默认连接是两个独立操作。"));
      const showSignIn = () => { signInHint.hidden = authentication.value !== "chatgpt"; };
      authentication.addEventListener("change", showSignIn);
      showSignIn();
      const model = entry("model", profile ? tr("Model", "模型") : tr("Default model", "默认模型"),
        profile ? tr("Any model ID the service offers; empty uses its default.",
          "服务支持的任意模型 ID；留空使用服务默认值。")
          : tr("Exact model ID. Custom IDs are welcome; empty uses the service default.",
            "填写完整模型 ID，也支持自定义模型；留空使用服务默认值。"), data.defaults?.models?.[provider.value] || "");
      model.classList.add("model-row");
      fields.model.setAttribute("aria-label", tr("Default model", "默认模型"));
      provider.addEventListener("change", () => {
        fields.model.placeholder = data.defaults?.models?.[provider.value] || "";
      });
      const effort = entry("reasoning_effort", tr("Reasoning effort", "推理强度"),
        tr("A level your model supports, such as low, medium or high.",
          "填写模型支持的级别，例如 low、medium 或 high。"), data.defaults?.reasoning_effort || "high");
      const tierSelect = (value, inherited = false) => {
        const choices = [["", inherited ? tr("Inherit connection", "继承连接设置")
          : tr("Unspecified (server default)", "未指定（跟随服务端）")],
        ["default", tr("Standard (default)", "标准（default）")],
        ["priority", tr("Priority (fast mode)", "优先（priority）")],
        ["auto", tr("Automatic (auto)", "自动（auto）")], ["flex", "Flex (flex)"],
        ["fast", "Fast (fast)"], ["ultrafast", "Ultrafast (ultrafast)"], ["scale", "Scale (scale)"]];
        // Preserve explicit values from newer APIs or compatible services when editing other settings.
        if (value && !choices.some(([key]) => key === value)) choices.push([value, value]);
        return select(choices, value || "");
      };
      const tier = tierSelect(values.service_tier);
      tier.setAttribute("aria-label", tr("Processing tier", "处理档位"));
      fields.service_tier = tier;
      const tierCard = card(tr("Processing tier", "处理档位"), tr(
        "Unspecified sends no tier. Model and effort stay unchanged. Availability and pricing depend on the service; "
          + "Priority/Fast can cost more. ChatGPT plan support is not confirmed. Applies to new conversations only.",
        "未指定时不发送档位，不改变模型和推理强度。支持情况和计费由服务决定，优先处理可能费用更高；"
          + "ChatGPT 订阅支持情况尚未确认。保存后仅影响新会话。"), tier);
      const tierRows = [tierCard];
      const showTiers = () => {
        for (const row of tierRows) row.hidden = provider.value !== "openai-responses";
      };
      provider.addEventListener("change", showTiers);
      showTiers();
      const connection = [
        card(tr("Protocol", "协议"), tr("How Freehand talks to the service", "Freehand 与服务通信的方式"), provider),
        entry("api_base", tr("Endpoint", "接口地址"), tr("Empty: the service's own. OpenAI APIs usually include /v1.",
          "留空使用服务默认地址。OpenAI 兼容接口通常需要包含 /v1。"), "https://…"),
        card(tr("Authentication", "认证方式"), tr("Automatic prefers ChatGPT on OpenAI's own endpoint. "
          + "Use API key for compatible services, or no authentication for a local server.",
        "自动模式在 OpenAI 官方接口优先使用 ChatGPT 登录；兼容服务选择 API 密钥，本地服务可选择无需认证。"), authentication),
        entry("api_key_env", tr("Key variable", "密钥变量"), tr("Environment first, then saved credentials. "
          + "Use a separate variable for a custom service to avoid reusing another service's key.",
        "优先读取环境变量，其次读取已保存的凭据。自定义服务请使用独立变量名，避免误用其他服务的密钥。"),
        "CUSTOM_API_KEY"),
      ];
      const keyState = { environment: tr("From the environment variable", "来自环境变量"),
        saved: tr("Saved on this computer. Paste a new one to replace it.", "已保存在本机。粘贴新密钥即可替换。") };
      const keyCard = profile
        ? card(tr("API key", "API 密钥"), keyState[profile.credential?.source]
          || tr("Needed before this connection can be used.", "设置后才能使用这个连接。"), key)
        : card(tr("Endpoint key", "接口密钥"), tr("Optional replacement. Stored in auth.json, not config.json. "
          + "A key from the environment takes priority.",
        "可选，用于保存或替换密钥。仅保存在 auth.json，不写入 config.json；环境变量中的密钥优先。"), key);
      if (profile && !ready && profile.id) keyCard.classList.add("needs");
      if (!profile) connection.push(keyCard);
      if (profile?.credential?.saved) connection.push(card(tr("Remove saved key", "移除已保存的密钥"), tr(
        "Applied when saving. Shared key variables affect other connections too; environment variables stay unchanged.",
        "保存时生效。不会删除环境变量；使用同一密钥变量的其他连接也会受影响。"),
      toggle(false, (on) => { removeKey = on; forgetChoices(); }, tr("Remove saved key", "移除已保存的密钥"))));
      const budgets = [
        entry("context_window", tr("Context window", "上下文窗口"), tr(
          "Tokens available for context. Your entry overrides the connection's catalog defaults.",
          "上下文可用 Token 数；手动填写可覆盖目录建议值。"), "", "tokens"),
        entry("max_output_tokens", tr("Output token limit", "输出 Token 上限"), tr(
          "Maximum tokens per reply. ChatGPT sign-in ignores this setting.",
          "每次回复的 Token 上限；ChatGPT 登录模式不使用此项。"), "", "tokens"),
      ];
      const limitNote = text("", "model-limit-note");
      limitNote.setAttribute("role", "status");
      const automaticLimits = new Map(), manualLimits = new Set(), scopedLimits = new Set();
      const removedModelLimits = new Set();
      const metadata = new Map();
      let limitsRevision = 0, limitsTimer;
      for (const name of ["context_window", "max_output_tokens"]) {
        if (fields[name].value) manualLimits.add(name);
        fields[name].addEventListener("input", () => {
          manualLimits.add(name);
          automaticLimits.delete(name);
          fields[name].removeAttribute("data-catalog");
          const row = modelRows.find((row) => row.box.isConnected && row.id.value.trim() === fields.model.value.trim());
          if (scopedLimits.has(name) && row) row.inputs[name].value = fields[name].value;
        });
      }
      const refreshLimits = async () => {
        clearTimeout(limitsTimer);
        const revision = ++limitsRevision, id = fields.model.value.trim();
        let info = metadata.get(id), failed = false;
        if (id && !info) {
          try {
            info = (await request("model-metadata", { model: id }, null)).metadata || {};
            metadata.set(id, info);
          } catch { failed = true; }
        }
        if (!active(body) || revision !== limitsRevision || fields.model.value.trim() !== id) return;
        const saved = modelRows.find((row) => row.box.isConnected && row.id.value.trim() === id)?.inputs || {};
        let found = false, filled = false;
        for (const name of ["context_window", "max_output_tokens"]) {
          // An empty explicit model override inherits the connection; do not silently pin a catalog value.
          const suggested = saved[name] ? saved[name].value : (!removedModelLimits.has(id) && info?.[name]);
          found ||= Boolean(suggested);
          // Even an intentionally cleared field must survive a late lookup or a subsequent model pick.
          if (manualLimits.has(name)) continue;
          const value = suggested ? String(suggested) : "";
          fields[name].value = value;
          automaticLimits.set(name, value);
          if (saved[name]) scopedLimits.add(name);
          if (value) {
            fields[name].dataset.catalog = "true";
            scopedLimits.add(name);
            filled = true;
          } else fields[name].removeAttribute("data-catalog");
        }
        limitNote.textContent = filled ? tr(
          "Model limits filled in · Saved for this model only. Your entries are kept; service limits may differ.",
          "已自动填入模型限额 · 自动值仅为此模型保存，保留手动填写值；服务实际限额可能不同。")
          : Object.keys(saved).length && !manualLimits.size ? tr(
            "This model inherits connection defaults. Empty output uses the runtime default.",
            "此模型沿用连接默认限额，输出上限留空时使用运行时默认值。")
          : found ? tr("Your manual limits are kept. You can also set limits for individual models below.",
            "已保留手动限额，也可在下方为单个模型设置限额。")
          : failed ? tr("Could not read the local catalog. You can still enter limits manually.",
            "暂时无法读取本地目录，仍可手动填写限额。")
          : id ? tr("No limits in the local catalog. Enter your service's limits, or leave empty for defaults.",
            "本地目录暂无此模型的限额。可按服务说明填写，或留空使用默认值。")
          : tr("Choose or type a model ID to fill limits from the local catalog. No network lookup is needed.",
            "选择或输入模型 ID，即可从本地目录填入限额，无需联网查询。");
      };
      fields.model.addEventListener("input", () => {
        ++limitsRevision;
        clearTimeout(limitsTimer);
        limitsTimer = setTimeout(refreshLimits, 150);
      });
      fields.model.addEventListener("change", () => { void refreshLimits(); });
      const requestFields = [
        jsonField("gateway", tr("Gateway (JSON)", "网关（JSON）"), tr(
          "Uses api_base, api_key_env, accounts and optional anthropic_api_base. Overrides the endpoint; "
            + "routes by model name.",
          "包含 api_base、api_key_env、accounts，可另设 anthropic_api_base。覆盖上面的地址，并按模型名称路由。")),
        jsonField("request_extra", tr("Extra request parameters (JSON)", "额外请求参数（JSON）"), tr(
          "Chat Completions only. For example: {\"temperature\": 0.7}. Not applied to Responses or Anthropic.",
          "仅用于 Chat Completions，例如 {\"temperature\": 0.7}；不作用于 Responses 或 Anthropic。")),
      ];
      const modelOptions = el("div", "model-overrides");
      modelOptions.append(el("h4", "", tr("Per-model overrides", "单模型覆盖")), text(tr(
        "Settings for one model ID of this connection. Empty fields use the connection's own.",
        "按完整模型 ID 单独设置；留空沿用连接的设置。")));
      const modelRows = [];
      const addModel = (id = "", values = {}) => {
        const box = el("div", "connection-model-row");
        const idField = field(tr("Model ID", "模型 ID"), id);
        idField.input.setAttribute("aria-label", "Override model ID");
        const inputs = {};
        for (const [key, title] of [["reasoning_effort", tr("Reasoning effort", "推理强度")],
          ["context_window", tr("Context window", "上下文窗口")],
          ["max_output_tokens", tr("Output token limit", "输出 Token 上限")]]) {
          const f = field(title, values[key] ?? "", key === "reasoning_effort" ? "text" : "number");
          f.input.setAttribute("aria-label", `Override ${key}`);
          inputs[key] = f.input;
          f.input.addEventListener("input", () => {
            if (idField.input.value.trim() !== fields.model.value.trim() || !scopedLimits.has(key)) return;
            fields[key].value = f.input.value;
            manualLimits.delete(key);
            automaticLimits.set(key, f.input.value);
          });
          box.append(f.wrap);
        }
        const modelTier = tierSelect(values.service_tier, true);
        modelTier.setAttribute("aria-label", "Override service_tier");
        inputs.service_tier = modelTier;
        const tierRow = field(tr("Processing tier", "处理档位"), "");
        tierRow.input.replaceWith(modelTier);
        tierRows.push(tierRow.wrap);
        box.append(tierRow.wrap);
        showTiers();
        // Request bodies remain opt-in raw JSON; they are never implied to work for every protocol.
        const extra = field(tr("Extra parameters (Chat only, JSON)", "额外参数（仅 Chat，JSON）"),
          values.request_extra ? JSON.stringify(values.request_extra, null, 2) : "", "textarea");
        extra.input.setAttribute("aria-label", "Override request_extra");
        inputs.request_extra = extra.input;
        box.prepend(idField.wrap);
        box.append(extra.wrap, button(tr("Remove model override", "移除模型覆盖"), () => {
          removedModelLimits.add(idField.input.value.trim());
          box.remove();
          void refreshLimits();
          box.dispatchEvent(new Event("input", { bubbles: true }));
          modelOptions.dispatchEvent(new Event("input", { bubbles: true }));
        }));
        modelRows.push({ box, id: idField.input, inputs });
        modelOptions.insertBefore(box, addOverride);
      };
      const addOverride = el("div", "override-add");
      addOverride.append(button(tr("Add model override", "添加模型覆盖"), () => {
        addModel(); modelOptions.dispatchEvent(new Event("input", { bubbles: true }));
      }));
      modelOptions.append(addOverride);
      for (const [id, config] of Object.entries(values.model_options || {})) addModel(id, config);
      const connectionState = () => JSON.stringify([provider.value, authentication.value, fields.api_base.value,
        fields.api_key_env.value, fields.gateway.value, key.value, removeKey]);
      let savedConnection = connectionState(), saving = false;
      const choices = select([["", tr("Choose a model…", "选择模型…")]], "", (picked) => {
        if (picked) {
          fields.model.value = picked;
          fields.model.dispatchEvent(new Event("input", { bubbles: true }));
          void refreshLimits();
        }
      });
      choices.setAttribute("aria-label", "Available models");
      const available = card(tr("Available models", "可用模型"),
        tr("From this saved connection. You can also type a custom ID below.", "来自当前编辑的已保存连接，也可以在下方填写自定义 ID。"),
        choices);
      const checkCard = profile?.id ? connectionCheckCard(profile.id, view.session,
        () => !saving && connectionState() === savedConnection) : null;
      const forgetChoices = () => { available.remove(); checkCard?.updateCheck(); };
      for (const node of [provider, authentication, fields.api_base, fields.api_key_env, fields.gateway, key]) {
        node.addEventListener("input", forgetChoices);
        node.addEventListener("change", forgetChoices);
      }
      const browse = button(tr("Load models", "加载模型列表"), async () => {
        if (connectionState() !== savedConnection) {
          toast(tr("Save connection changes before loading models.", "请先保存连接配置，再加载模型列表。"));
          return;
        }
        const connection = savedConnection;
        if (profile && !profile.id) {
          toast(tr("Save this connection before loading models.", "请先保存连接，再加载模型列表。"));
          return;
        }
        const got = profile ? await checkConnection(profile.id, view.session) : await api(withCwd("/api/models"));
        if (!active(body) || saving || connectionState() !== connection) return;
        if (got.error) throw got.error;
        for (const [id, info] of Object.entries(got.metadata || {})) metadata.set(id, info);
        choices.replaceChildren();
        for (const [id, label] of [["", tr("Choose a model…", "选择模型…")],
          ...got.models.map((id) => [id, id])]) {
          const option = el("option", "", label); option.value = id; choices.append(option);
        }
        if (got.models.length) model.before(available);
        else {
          available.remove();
          toast(tr("No models listed. You can still enter a custom ID.", "服务未返回模型列表，仍可手动填写模型 ID。"));
        }
      });
      // a link under the field it fills, so the box lines up with every other box
      browse.className = "link-btn load-models";
      model.querySelector(".what").append(browse);
      const save = button(profile ? tr("Save", "保存") : tr("Save defaults", "保存默认配置"), async () => {
        const selectedModel = fields.model.value.trim();
        await refreshLimits();
        if (fields.model.value.trim() !== selectedModel) throw new Error(tr(
          "The selected model changed. Review its limits and save again.", "所选模型已更改，请确认限额后重新保存。"));
        const next = { provider: provider.value, auth: authentication.value };
        if (!modelOnly) next.unbounded_connection_retries = network;
        const overrides = Object.create(null);
        for (const entry of modelRows.filter((r) => r.box.isConnected)) {
          const id = entry.id.value.trim();
          if (!id || Object.hasOwn(overrides, id)) throw new Error(tr(
            "Each override needs a unique model ID.", "每项覆盖需要填写不重复的模型 ID。"));
          overrides[id] = {};
          for (const [key, input] of Object.entries(entry.inputs)) {
            const value = input.value.trim();
            if (!value || (key === "service_tier" && provider.value !== "openai-responses")) continue;
            if (key === "request_extra") {
              try { overrides[id][key] = JSON.parse(value); }
              catch { throw new Error(tr("Extra parameters must be valid JSON.", "额外参数必须是有效 JSON。")); }
            } else overrides[id][key] = ["reasoning_effort", "service_tier"].includes(key) ? value : Number(value);
          }
        }
        for (const [name, node] of Object.entries(fields)) {
          const typed = name === "service_tier" && provider.value !== "openai-responses" ? "" : node.value.trim();
          const automatic = automaticLimits.has(name) && typed === automaticLimits.get(name);
          if (automatic || scopedLimits.has(name) && selectedModel) {
            // Edits to a suggested limit must change that model's value, not a lower-priority connection default.
            if (selectedModel && typed) {
              overrides[selectedModel] ||= {};
              if (automatic) overrides[selectedModel][name] ??= Number(typed);
              else overrides[selectedModel][name] = Number(typed);
            } else if (selectedModel && overrides[selectedModel] && !automatic) {
              delete overrides[selectedModel][name];
              if (!Object.keys(overrides[selectedModel]).length) delete overrides[selectedModel];
            }
            next[name] = null;
          } else if (["gateway", "request_extra", "shell_environment_policy"].includes(name) && typed) {
            try {
              next[name] = JSON.parse(typed);
              if (!next[name] || Array.isArray(next[name]) || typeof next[name] !== "object") throw new Error();
            } catch { throw new Error(tr(`${name} must be a JSON object.`, `${name} 必须是 JSON 对象。`)); }
          } else next[name] = !typed ? null : numbers.has(name) ? Number(typed) : typed;
        }
        next.model_options = Object.keys(overrides).length ? overrides : null;
        const name = next.gateway?.api_key_env || next.api_key_env
          || (next.provider === "anthropic" ? "ANTHROPIC_API_KEY" : "OPENAI_API_KEY");
        if (key.value && !/^[A-Z_][A-Z0-9_]{0,100}$/.test(name)) {
          throw new Error(tr("Use an uppercase key variable, such as CUSTOM_API_KEY.",
            "请使用大写密钥变量名，例如 CUSTOM_API_KEY。"));
        }
        if (authentication.value === "chatgpt" && (next.provider !== "openai-responses" || next.gateway
            || next.api_base && next.api_base.replace(/\/+$/, "") !== "https://api.openai.com/v1")) {
          throw new Error(tr("ChatGPT sign-in is only for the official OpenAI Responses endpoint.",
            "ChatGPT 登录仅用于 OpenAI 官方 Responses 接口。"));
        }
        // Lock the submitted draft so a late refresh cannot discard edits made during the save.
        // the whole page, Models' way back included, not only the form
        let lock = body.closest(".connections-panel") || body;
        lock = lock.parentElement?.closest("[data-section]") || lock;
        const controls = [...lock.querySelectorAll("input, select, textarea, button")]
          .map((node) => [node, node.disabled]);
        for (const [node] of controls) node.disabled = true;
        saving = true;
        try {
          let result;
          if (profile) {
            result = await post("connection", { id: profile.id || null, name: profileName.value,
              config: next, key: key.value || null, remove_key: removeKey, default: makeDefault });
            key.value = "";
          } else await post("advanced", { values: next });
          if (!profile && key.value) {
            try { await post("endpoint-key", { name, key: key.value }); }
            catch (error) { throw new Error(tr("Defaults saved, but the key was not saved: ",
              "默认配置已保存，但密钥保存失败：") + error.message); }
            key.value = "";
          }
          savedConnection = connectionState();
          await loadOverview();
          if (!view.session) { view.models = null; drawModel(); log.replaceChildren(welcome()); }
          if (options.saved) await options.saved(result);
          toast(profile && !options.isDefault && !makeDefault ? tr("Connection saved", "连接已保存")
            : tr("Defaults saved for new conversations", "已保存新会话默认值"));
        } finally {
          saving = false;
          for (const [node, disabled] of controls) node.disabled = disabled;
        }
      }, "ink");
      const identity = [];
      if (options.presets) {
        const presets = select(options.presets.map((p) => [p.id, p.name]), profile.preset || "custom");
        presets.setAttribute("aria-label", "Service preset");
        presets.addEventListener("change", guard(async () => {
          if (!await options.pickPreset(presets.value)) presets.value = profile.preset || "custom";
        }));
        identity.push(card(tr("Service", "服务"), tr("A known service, or any compatible endpoint.",
          "选择已知服务，或任意兼容接口。"), presets));
      }
      if (profile) identity.push(card(tr("Name", "名称"), "", profileName));
      const forNew = profile && !profile.id ? [card(tr("Use for new conversations", "用于新会话"), "",
        toggle(false, (on) => { makeDefault = on; }, tr("Use for new conversations", "用于新会话")))] : [];
      // A key means nothing to a ChatGPT sign-in or to a local server without authentication.
      const showKey = () => {
        keyCard.hidden = provider.value === "copilot" || (Boolean(profile)
          && ["chatgpt", "none"].includes(authentication.value));
      };
      authentication.addEventListener("change", showKey);
      showKey();
      if (modelOnly) {
        body.replaceChildren(...identity, ...(checkCard ? [checkCard] : []), model, ...budgets, limitNote,
          effort, tierCard, keyCard, ...forNew, signInHint,
          disclosure(tr("Endpoint and authentication", "接口与认证"), ...connection, ...requestFields),
          disclosure(tr("Per-model overrides", "单模型覆盖"), modelOptions),
          actions("", ...(options.footer || []), save));
      }
      if (profile && !profile.id && profile.preset === "custom") body.querySelector("details").open = true;
      void refreshLimits();
    },
    async skills(body) {
      const data = await request("skills");
      if (!active(body)) return;
      // a skill's own words for what it is for, from the description line of its front matter
      const about = (words) => ((words || "").match(/^description:\s*["']?(.+?)["']?\s*$/m) || [])[1] || "";
      const name = textBox("", "text", "release-notes"), content = field("SKILL.md", "", "textarea");
      name.setAttribute("aria-label", tr("Skill name", "技能名称"));
      content.input.rows = 14;
      content.input.placeholder = "---\nname: release-notes\ndescription: Write release notes from the git log\n---\n";
      let editing = false;
      const sheet = el("div", "settings-block skill-editor");
      sheet.hidden = true;
      const edit = (skill) => {
        name.value = skill ? skill.name : ""; content.input.value = skill ? skill.text : ""; editing = Boolean(skill);
        sheet.hidden = false;
        (skill ? content.input : name).focus();
      };
      const upload = el("input"); upload.type = "file"; upload.accept = ".md,text/markdown"; upload.hidden = true;
      upload.setAttribute("aria-label", "Import SKILL.md");
      upload.addEventListener("change", guard(async () => {
        const file = upload.files[0]; if (!file) return;
        if (file.size > 1e6) throw new Error("Skill files are limited to 1 MB.");
        edit(null);
        content.input.value = await file.text();
        name.value = (about(content.input.value) && (content.input.value.match(/^name:\s*(.+)$/m) || [])[1]?.trim())
          || file.name.replace(/\.md$/i, "").replace(/^SKILL$/i, "");
        upload.value = "";
      }));
      const rows = data.items.map((skill) => card(skill.name, about(skill.text) || short(skill.path),
        button(tr("Edit", "编辑"), () => edit(skill)),
        button(tr("Remove…", "移除…"), async () => {
          if (await danger("Remove skill?", skill.name, "Remove")) {
            await post("skill", { name: skill.name, remove: true, confirm: true }); await open("skills");
          }
        }, "danger")));
      const nameRow = card(tr("Name", "名称"), tr("Letters, digits and dashes", "字母、数字和连字符"), name);
      sheet.append(el("h3", "", tr("Write a skill", "编写技能")), nameRow, content.wrap,
        actions(tr("Review a skill before you save it: conversations follow it.", "保存前请检查：会话会照做。"),
          button(tr("Cancel", "取消"), () => { sheet.hidden = true; }, "quiet-btn"),
          button(tr("Save skill", "保存技能"), async () => {
            const exists = data.items.some((s) => s.name === name.value.trim());
            if (exists && !editing && !await danger("Replace skill?", "New conversations can discover these "
              + "instructions.", "Replace")) return;
            await post("skill", { name: name.value.trim(), text: content.input.value, replace: editing || exists });
            await open("skills"); toast("Skill saved");
          }, "ink")));
      body.replaceChildren(heading(tr("Your skills", "你的技能"),
        button(tr("Import…", "导入…"), () => upload.click()), button(tr("New skill", "新建技能"), () => edit(null))),
      ...rows, ...(rows.length ? [] : [el("div", "card empty", tr("No skills yet. Write one, or import a SKILL.md.",
        "还没有技能。新建一个，或导入 SKILL.md。"))]), upload, sheet);
    },
    async appearance(body) {
      body.replaceChildren();
      // the theme is kept by the server (every page and window shares it); the rest below is this browser's
      const themeNow = ["light", "dark"].includes(document.documentElement.dataset.theme)
        ? document.documentElement.dataset.theme : "system";
      const change = (key, v) => { prefs[key] = v; keep("freehand.appearance", prefs); applyAppearance(); };
      const builtInFonts = [["system", tr("System", "系统")], ["serif", tr("Serif", "衬线")],
        ["mono", tr("Monospace", "等宽")]];
      const fallbackSystemFonts = ["Segoe UI", "Inter", "SF Pro Text", "Helvetica Neue", "Noto Sans",
        "DejaVu Sans", "Ubuntu", "Roboto", "Georgia", "Cascadia Mono", "Consolas", "JetBrains Mono", "Fira Code"];
      let installedFonts = fallbackSystemFonts;
      if (desktop?.listFonts) {
        try {
          const fromOs = await desktop.listFonts();
          if (Array.isArray(fromOs) && fromOs.length) installedFonts = fromOs;
        } catch { /* OS font enumeration unavailable or restricted; keep safe fallback list */ }
      }
      if (!active(body)) return;
      const safeFontName = (name) => typeof name === "string" && name.trim().length > 0 && name.trim().length <= 64
        && !/[;{}()'"\\<>`\r\n]/.test(name);
      const uniqueFonts = [...new Set(installedFonts.map((f) => String(f || "").trim()).filter(safeFontName))];
      if (prefs.font && !["system", "serif", "mono"].includes(prefs.font) && safeFontName(prefs.font)
        && !uniqueFonts.includes(prefs.font)) {
        uniqueFonts.unshift(prefs.font);
      }
      const fontOptions = [...builtInFonts, ...uniqueFonts.map((name) => [name, name])];
      const font = select(fontOptions, prefs.font || "system", (v) => change("font", v));
      // a size to pick from a list, as in the system's own settings, not a number to type and check
      const px = Math.min(22, Math.max(12, Number(prefs.size) || 14));
      const sizes = [...new Set([12, 13, 14, 15, 16, 17, 18, 20, 22, px])].sort((a, b) => a - b);
      const fontSize = select(sizes.map((n) => [String(n), `${n} px`]), String(px), (v) => change("size", Number(v)));
      const rawLocales = Array.isArray(window.freehandLocales) && window.freehandLocales.length
        ? window.freehandLocales : [["en", "English"], ["zh", "简体中文"]];
      const localeOptions = rawLocales
        .map((item) => Array.isArray(item) ? [String(item[0] || ""), String(item[1] || "")]
          : [String(item?.code || ""), String(item?.label || "")])
        .filter(([code, name]) => Boolean(code && name));
      const activeLang = localeOptions.some(([code]) => code === prefs.language) ? prefs.language : "en";
      const language = select(localeOptions, activeLang, (v) => {
        change("language", v);
        if (active(body)) panels.appearance(body);
      });
      font.dataset.noI18n = "1";
      language.dataset.noI18n = "1";
      font.setAttribute("aria-label", tr("Font", "字体"));
      fontSize.setAttribute("aria-label", tr("Font size", "字号"));
      language.setAttribute("aria-label", tr("Language", "语言"));
      body.append(el("h3", "", tr("Appearance", "外观")),
        card(tr("Theme", "主题"), tr("System follows your computer's light or dark setting",
          "“系统”跟随电脑的浅色或深色设置"), seg([["system", tr("System", "系统"), "monitor"],
          ["light", tr("Light", "浅色"), "sun"], ["dark", tr("Dark", "深色"), "moon"]], themeNow, async (choice) => {
          applyTheme(choice);                           // at once, before the server has it
          try { await api("/api/settings", { key: "web_theme", value: choice, ...locationBody() }); }
          catch (err) { toast(err.message); }
          if (active(body)) panels.appearance(body);
        })),
        card(tr("Density", "密度"), tr("Room between lines of lists and messages", "列表与消息的间距"),
          seg([["comfortable", tr("Comfortable", "舒适")], ["compact", tr("Compact", "紧凑")]], prefs.density,
            (v) => { change("density", v); if (active(body)) panels.appearance(body); })),
        el("h3", "", tr("Text", "文字")),
        card(tr("Font", "字体"), tr("System or installed font used across the interface", "界面与对话使用的系统或已安装字体"), font),
        card(tr("Font size", "字号"), tr("Applies immediately across conversations and settings", "立即应用于对话和设置界面"), fontSize),
        el("h3", "", tr("Language", "语言")),
        card(tr("Language", "语言"), tr("Of Freehand's own words; the model answers in yours", "界面语言；模型会用你的语言回答"),
          language),
        el("h3", "", tr("Raw token display", "原始 Token 显示")),
        card(
          tr("Show raw generated tokens", "显示原始生成 Token"),
          tr("Display verbatim unformatted model output tokens live instead of rendered Markdown",
            "实时显示未经格式化的原始模型输出文本，而非 Markdown 渲染结果"),
          toggle(Boolean(prefs.showRawTokens), (on) => {
            change("showRawTokens", on);
            window.freehandRefreshRawDisplay?.();
          }, tr("Show raw generated tokens", "显示原始生成 Token")),
        ),
        card(
          tr("Show raw thinking tokens", "显示原始思考 Token"),
          tr("Stream and display raw model reasoning/thinking tokens whenever the model produces them",
            "在模型输出推理/思考过程时实时显示原始思考 Token"),
          toggle(Boolean(prefs.showRawThinking), (on) => {
            change("showRawThinking", on);
            window.freehandRefreshRawDisplay?.();
          }, tr("Show raw thinking tokens", "显示原始思考 Token")),
        ));
    },
    async shortcuts(body) {
      body.replaceChildren();
      const bindings = recall("freehand.keybindings", {});
      let cancelActiveRecord = null;
      const stopRecording = () => {
        if (cancelActiveRecord) {
          const fn = cancelActiveRecord;
          cancelActiveRecord = null;
          fn();
        }
      };
      const settingsDialog = body.closest("dialog");
      if (settingsDialog) settingsDialog.addEventListener("close", stopRecording, { once: true });
      for (const [id, fallback] of Object.entries(defaultKeys)) {
        const title = { new: tr("New conversation", "新建会话"), switcher: tr("Go anywhere", "快速跳转"),
          settings: tr("Settings", "设置"), sidebar: tr("Show or hide the sidebar", "显示或隐藏侧边栏"),
          terminal: tr("Terminal", "终端"), panel: tr("Side panel", "侧边面板"), files: tr("Files", "文件"),
          git: "Git", tasks: tr("Activity", "活动"), health: tr("About", "关于") }[id] || label(id);
        const bind = button(pretty(bindings[id] || fallback), () => {
          stopRecording();
          bind.textContent = tr("Press keys…", "请按键…");
          bind.classList.add("recording");
          recordingKey = true;
          const finish = () => {
            document.removeEventListener("keydown", capture, true);
            recordingKey = false;
            bind.classList.remove("recording");
            if (cancelActiveRecord === cancel) cancelActiveRecord = null;
          };
          const cancel = () => {
            finish();
            if (active(body)) bind.textContent = pretty(bindings[id] || fallback);
          };
          const capture = (e) => {
            e.preventDefault(); e.stopImmediatePropagation();
            if (["Meta", "Control", "Alt", "Shift"].includes(e.key)) return;
            finish();
            if (!active(body)) return;
            if (e.key === "Escape") { bind.textContent = pretty(bindings[id] || fallback); return; }
            const combo = chord(e);
            const isFunctionKey = /^F([1-9]|1[0-2])$/.test(e.key);
            const hasModifier = e.altKey || e.ctrlKey || e.metaKey;
            const validKey = isFunctionKey || (hasModifier && e.key.length === 1);
            const reserved = ["Mod+Q", "Mod+W", "Mod+R", "Mod+L", "Mod+T", "Mod+C", "Mod+V", "Mod+X", "Mod+Z", "Mod+A"];
            if (!validKey || reserved.includes(combo)
              || Object.entries({ ...defaultKeys, ...bindings }).some(([k, v]) => k !== id && v === combo)) {
              toast(tr("Choose a unique modified shortcut or F1-F12. Editing and system shortcuts are reserved.",
                "请选择不重复的组合键或 F1-F12。编辑和系统快捷键不可覆盖。"));
              bind.textContent = pretty(bindings[id] || fallback); return;
            }
            bindings[id] = combo;
            keep("freehand.keybindings", bindings);
            bind.dataset.combo = combo;
            bind.textContent = pretty(combo);
            syncKeys();
            toast(tr("Shortcut updated", "快捷键已更新"));
          };
          cancelActiveRecord = cancel;
          document.addEventListener("keydown", capture, true);
        }, "keys-button");
        bind.dataset.combo = bindings[id] || fallback;
        bind.title = tr("Choose, then press the new keys. Esc keeps this one.", "点击后按下新的组合键，Esc 保持不变。");
        const rowControls = el("span", "section-tools");
        rowControls.append(bind);
        if (bindings[id] && bindings[id] !== fallback) {
          rowControls.append(button(tr("Reset", "重置"), () => {
            stopRecording();
            delete bindings[id];
            keep("freehand.keybindings", bindings);
            syncKeys();
            panels.shortcuts(body);
          }, "quiet-btn"));
        }
        body.append(card(title, "", rowControls));
      }
      body.append(actions("", button(tr("Restore defaults", "恢复默认"), () => {
        stopRecording();
        keep("freehand.keybindings", {});
        syncKeys();
        panels.shortcuts(body);
        toast(tr("Shortcuts restored to defaults", "已恢复默认快捷键"));
      }, "quiet-btn")));
    },
    async health(body) {
      const data = await request("health");
      if (!active(body)) return;
      const draftError = window.freehandStorage?.error;
      const help = [];
      help.push(card(tr("Diagnostics", "诊断信息"), tr("The service's state for a bug report, without your files or "
        + "keys", "用于反馈问题的服务状态，不含文件与密钥"), button(tr("Copy diagnostics", "复制诊断信息"),
        () => copy(JSON.stringify({ ...data, home: "[local user directory]", origin: location.origin,
          draft_error: window.freehandStorage?.error || null }, null, 2)))));
      help.push(card(tr("The message box", "输入框"), tr("What you are writing is saved as you type",
        "输入的内容会随时保存"), button(tr("Flush drafts", "立即保存草稿"), async () => {
        keepDraft(); saveDrafts(); await window.freehandStorage.flush(); toast(tr("Drafts saved", "草稿已保存"));
      }), button(tr("Export current draft", "导出当前草稿"), () => {
        const blob = new Blob([JSON.stringify({ text: input.value, files: view.files, images: view.images },
          null, 2)], { type: "application/json" });
        const link = el("a"); link.href = URL.createObjectURL(blob); link.download = "freehand-draft.json";
        link.click(); setTimeout(() => URL.revokeObjectURL(link.href), 5000);
      })));
      if (desktop?.restartService) help.push(card(tr("Restart the service", "重启服务"), tr("Running turns stop a "
        + "restart. Terminals close; conversations and drafts are kept.", "运行中的任务会阻止重启。终端会关闭，会话与草稿"
        + "会保留。"), button(tr("Restart service…", "重启服务…"), async () => {
        if (await danger("Restart local service?", "Running agent tasks block restart. Local terminals will be "
          + "closed. Conversations and saved drafts are kept.", "Restart")) {
          keepDraft(); saveDrafts(); await window.freehandStorage.flush(); await desktop.restartService();
        }
      })));
      help.push(card(
        tr("Custom Fork Build (FreeHand-NVM)", "自定义分支构建（FreeHand-NVM）"),
        tr("Upstream auto-updates are disabled to protect local C99 native modifications. Update manually via git pull and desktop/native/build.ps1.",
          "已禁用上游自动更新以保护本地 C99 原生改动。请通过 git pull 与 desktop/native/build.ps1 手动更新。"),
        value(tr("Manual Git updates", "手动 Git 更新")),
      ));
      const config = card(tr("Configuration", "配置"), data.config_ok ? "" : data.config_error,
        value(data.config_ok ? tr("Valid", "有效") : tr("Invalid", "无效")));
      if (!data.config_ok) config.append(button(tr("Back up and reset…", "备份并重置…"), async () => {
        if (await danger("Reset invalid configuration?", "The original file is backed up, never discarded.",
          "Back up & reset")) {
          const done = await post("repair-config", { confirm: true }); toast(`Backup: ${done.backup}`); open("health");
        }
      }, "danger"));
      body.replaceChildren(el("h3", "", tr("Local service", "本机服务")),
        card(tr("Status", "状态"), tr(`Started ${new Date(data.started * 1000).toLocaleString()}`,
          `启动于 ${new Date(data.started * 1000).toLocaleString()}`), value(data.busy ? tr("Working", "运行中")
          : tr("Healthy · idle", "正常 · 空闲"))),
        card(tr("Process", "进程"), "", value(`PID ${data.pid}`)),
        card("Git", "", value(data.git ? tr("Available", "可用") : tr("Not found", "未找到"))),
        card(tr("Storage", "存储"), tr(`${size(data.ui_bytes)} of interface data · ${data.terminals} terminals`,
          `界面数据 ${size(data.ui_bytes)} · ${data.terminals} 个终端`), value(tr(`${size(data.disk_free)} free`,
          `剩余 ${size(data.disk_free)}`))),
        config,
        ...(draftError ? [text(draftError, "lede warn")] : []),
        el("h3", "", tr("Help", "帮助")), ...help);
    },
    logs: async (body, sid) => {
      if (!sid) { explainFolder(body); return; }
      let activeLevel = "ALL";
      let activeSubsys = "";
      let searchQuery = "";
      let autoFollow = true;
      let items = [];
      let counts = { TRACE: 0, DEBUG: 0, INFO: 0, WARN: 0, ERROR: 0, SECURITY: 0 };

      const head = el("div", "logs-head");
      const title = el("h3", "", tr("Live Logs", "实时日志"));
      const followLabel = el("label", "logs-follow");
      const followBox = el("input");
      followBox.type = "checkbox";
      followBox.checked = true;
      followBox.addEventListener("change", () => { autoFollow = followBox.checked; });
      followLabel.append(followBox, el("span", "", tr("Auto-follow", "自动跟随")));
      const downloadExport = async (fmt) => {
        const res = await request("logs-export", { format: fmt }, sid);
        const blob = new Blob([res.content || ""], { type: res.mime || "text/plain;charset=utf-8" });
        const link = el("a");
        link.href = URL.createObjectURL(blob);
        link.download = res.filename || `freehand-logs.${fmt}`;
        link.click();
        setTimeout(() => URL.revokeObjectURL(link.href), 5000);
        toast(fmt === "txt" ? tr("Export TXT", "导出 TXT") : tr("Export JSONL", "导出 JSONL"));
      };
      const btnJsonl = button(tr("Export JSONL", "导出 JSONL"), () => downloadExport("jsonl"), "quiet-btn");
      const btnTxt = button(tr("Export TXT", "导出 TXT"), () => downloadExport("txt"), "quiet-btn");
      const rgStrip = el("div", "logs-rg-strip");
      const updateRgStrip = (st) => {
        if (!st) return;
        const v = String(st.verdict || "ok").toUpperCase();
        rgStrip.className = `logs-rg-strip rg-${st.verdict || "ok"}`;
        rgStrip.textContent = `RAM ${st.ram_pct ?? 0}% · VRAM ${st.vram_pct ?? 0}% · Commit ${st.commit_pct ?? 0}% · ${v} · ${st.hardware_profile || "Auto"} (${st.engine || "c99"})`;
      };
      const fetchRgStrip = async () => {
        try {
          const r = await request("resource-status", {}, sid);
          if (active(body)) updateRgStrip(r.status);
        } catch {
          // Ignore transient disconnect.
        }
      };
      const onLiveRg = (ev) => {
        if (!active(body)) { window.removeEventListener("freehand-resource-guard", onLiveRg); return; }
        if (ev.detail) updateRgStrip(ev.detail);
      };
      window.addEventListener("freehand-resource-guard", onLiveRg);
      const btnRefresh = button(tr("Refresh", "刷新"), () => { fetchLogs(); fetchRgStrip(); }, "quiet-btn");
      const headTools = el("span", "logs-tools");
      headTools.append(followLabel, btnRefresh, btnJsonl, btnTxt);
      head.append(title, headTools);

      const filters = el("div", "logs-filters");
      const pillsWrap = el("div", "logs-pills");
      const subSel = el("select", "logs-select");
      subSel.title = tr("Filter by subsystem", "按子系统过滤");
      for (const [val, lbl] of [
        ["", tr("All subsystems", "全部子系统")], ["stream", "stream"], ["tool", "tool"],
        ["guard", "guard"], ["resource", "resource"], ["vctx", "vctx"], ["c99", "c99"], ["harness", "harness"],
      ]) {
        const opt = el("option", "", lbl);
        opt.value = val;
        subSel.append(opt);
      }
      subSel.addEventListener("change", () => { activeSubsys = subSel.value; fetchLogs(); });
      const qInput = textBox("", "search", tr("Search logs…", "搜索日志…"));
      qInput.classList.add("logs-search");
      let qTimer = 0;
      qInput.addEventListener("input", () => {
        searchQuery = qInput.value.trim();
        clearTimeout(qTimer);
        qTimer = setTimeout(() => fetchLogs(), 180);
      });
      filters.append(pillsWrap, subSel, qInput);

      const list = el("div", "logs-list");
      const renderPills = () => {
        const total = Object.values(counts).reduce((a, b) => a + Number(b || 0), 0);
        const defs = [
          ["ALL", `${tr("All", "全部")} (${total})`],
          ["ERROR", `ERROR (${counts.ERROR || 0})`],
          ["WARN", `WARN (${counts.WARN || 0})`],
          ["SECURITY", `SEC (${counts.SECURITY || 0})`],
          ["INFO", `INFO (${counts.INFO || 0})`],
          ["DEBUG", `DEBUG (${counts.DEBUG || 0})`],
          ["TRACE", `TRACE (${counts.TRACE || 0})`],
        ];
        pillsWrap.replaceChildren(...defs.map(([lv, txt]) => {
          const b = el("button", `logs-pill lvl-${lv.toLowerCase()}${activeLevel === lv ? " on" : ""}`, txt);
          b.type = "button";
          b.addEventListener("click", () => { activeLevel = lv; fetchLogs(); });
          return b;
        }));
      };
      const rowNode = (rec) => {
        const lvl = String(rec.level || "INFO").toUpperCase();
        const r = el("div", `logs-row lvl-${lvl.toLowerCase()}`);
        const top = el("div", "logs-row-top");
        top.append(
          el("span", "logs-time", rec.time || ""),
          el("span", `logs-lvl lvl-${lvl.toLowerCase()}`, lvl),
          el("span", "logs-sub", rec.subsys || "core"),
          el("span", "logs-msg", rec.msg || ""),
        );
        if (rec.redactions > 0) {
          const red = el("span", "logs-redacted", `🔒 ${rec.redactions}`);
          red.title = "C99 ABI v4 secret redaction applied";
          top.append(red);
        }
        r.append(top);
        const f = rec.fields || {};
        const keys = Object.keys(f);
        if (keys.length) {
          const kv = el("div", "logs-fields", keys.map((k) => `${k}=${f[k]}`).join(" · "));
          r.append(kv);
        }
        return r;
      };
      const drawList = () => {
        if (!items.length) {
          list.replaceChildren(el("div", "logs-empty", tr("No log entries match the current filter.", "当前筛选条件下没有日志条目。")));
          return;
        }
        list.replaceChildren(...items.map(rowNode));
        if (autoFollow) list.scrollTop = list.scrollHeight;
      };
      const fetchLogs = async () => {
        if (!active(body)) return;
        const params = { limit: "300" };
        if (activeLevel !== "ALL") params.levels = activeLevel;
        if (activeSubsys) params.subsys = activeSubsys;
        if (searchQuery) params.q = searchQuery;
        try {
          const data = await request("logs", params, sid);
          if (!active(body)) return;
          items = data.items || [];
          counts = data.counts || counts;
          renderPills();
          drawList();
        } catch (err) {
          if (active(body)) list.replaceChildren(text(err.message || "Failed to load logs", "wb-error"));
        }
      };
      const onLiveLog = (ev) => {
        if (!active(body)) { window.removeEventListener("freehand-event-log", onLiveLog); return; }
        const rec = ev.detail;
        if (!rec || view.session !== sid) return;
        const lvl = String(rec.level || "INFO").toUpperCase();
        counts[lvl] = (counts[lvl] || 0) + 1;
        renderPills();
        if (activeLevel !== "ALL" && lvl !== activeLevel) return;
        if (activeSubsys && rec.subsys !== activeSubsys) return;
        if (searchQuery && !(`${rec.msg || ""} ${JSON.stringify(rec.fields || {})}`).toLowerCase().includes(searchQuery.toLowerCase())) return;
        items.push(rec);
        if (items.length > 300) items.shift();
        if (items.length === 1) list.replaceChildren(rowNode(rec));
        else list.append(rowNode(rec));
        if (autoFollow) list.scrollTop = list.scrollHeight;
      };
      window.addEventListener("freehand-event-log", onLiveLog);
      body.replaceChildren(head, rgStrip, filters, list);
      fetchRgStrip();
      await fetchLogs();
    },
  };

  function chord(e) {
    const key = /^F([1-9]|1[0-2])$/.test(e.key || "") ? e.key
      : /^Key[A-Z]$/.test(e.code || "") ? e.code.slice(3)
      : /^Digit[0-9]$/.test(e.code || "") ? e.code.slice(5) : (e.key || "").toUpperCase();
    return [(e.ctrlKey || e.metaKey) ? "Mod" : "", e.altKey ? "Alt" : "", e.shiftKey ? "Shift" : "", key]
      .filter(Boolean).join("+");
  }
  document.addEventListener("keydown", (event) => {
    if (recordingKey || event.isComposing || dialog.open) return;
    const bindings = { ...defaultKeys, ...recall("freehand.keybindings", {}) };
    const combo = chord(event), found = Object.entries(bindings).find(([, key]) => key === combo);
    // in the terminal every key is the shell's, but the ones that hide it or the panel
    if (event.target.closest?.(".termdock") && !(found && ["terminal", "panel"].includes(found[0]))) return;
    if (found) {
      event.preventDefault(); event.stopImmediatePropagation();
      const actions = { new: clearSession, switcher: commandPalette, settings: () => openSettings(),
        sidebar: toggleSide, terminal: () => window.freehandPanels?.terminal.toggle(),
        panel: () => window.freehandPanels?.togglePanel() };
      if (actions[found[0]]) actions[found[0]](); else open(found[0]);
    } else if (Object.values(defaultKeys).includes(combo)) {
      event.preventDefault(); event.stopImmediatePropagation();
    }
  }, true);
  function applyAppearance() {
    const root = document.documentElement;
    const langCode = prefs.language || "en";
    if (window.freehandLanguage) window.freehandLanguage(langCode);
    else root.lang = langCode === "zh" ? "zh-CN" : langCode;
    root.dataset.density = prefs.density || "comfortable";
    const fontChoice = String(prefs.font || "system").trim();
    if (["system", "serif", "mono"].includes(fontChoice)) {
      root.dataset.font = fontChoice;
      delete root.dataset.fontCustom;
      root.style.removeProperty("--user-font-family");
    } else if (fontChoice.length <= 64 && !/[;{}()'"\\<>`\r\n]/.test(fontChoice)) {
      root.dataset.font = "custom";
      root.dataset.fontCustom = "1";
      root.style.setProperty("--user-font-family", `"${fontChoice}", var(--sans)`);
    } else {
      root.dataset.font = "system";
      delete root.dataset.fontCustom;
      root.style.removeProperty("--user-font-family");
    }
    const clampedPx = Math.min(22, Math.max(12, Number(prefs.size) || 14));
    root.style.setProperty("--user-font-size", `${clampedPx}px`);
    root.style.setProperty("--user-font-scale", String(clampedPx / 14));
    const translations = { "#new span": "New conversation", "#settings span": "Settings",
      "#conversations-heading": "Conversations", "#projects-heading": "Projects" };
    for (const [selector, baseLabel] of Object.entries(translations)) {
      const node = document.querySelector(selector);
      if (node && langCode === "en") node.textContent = baseLabel;
    }
    if (langCode === "en") {
      input.placeholder = "Ask anything, or describe a task";
      if (!view.state?.title && !$("title").isContentEditable) $("title").textContent = "New conversation";
    }
    window.freehandLanguage?.(langCode);
  }
  const inbox = $("inbox");
  inbox.prepend(activityGlyph());
  inbox.addEventListener("click", () => open("tasks"));
  const storageStatus = el("button", "draft-storage-status");
  storageStatus.textContent = window.freehandStorage?.error || "";
  storageStatus.hidden = !storageStatus.textContent;
  storageStatus.setAttribute("role", "status");
  storageStatus.addEventListener("click", async () => {
    if (await window.freehandStorage.flush()) return;
    open("health");
  });
  $("dock").prepend(storageStatus);
  addEventListener("freehand-storage", (event) => {
    storageStatus.textContent = event.detail; storageStatus.hidden = !event.detail;
  });
  // Settings opening anew: Models starts from its overview, or from adding *adding* when a page asked for that
  const resetModels = (adding = null) => {
    connectionsCache = null;
    for (const key of Object.keys(modelsView)) delete modelsView[key];
    if (adding === "advanced") modelsView.advanced = "active";     // the default connection's full editor
    else if (adding) modelsView.adding = adding;
  };
  window.freehandWorkbench = { open, render, feedback, editor, resetModels, selected: () => selected,
    actions: () => sections.map((s) => ({
      label: label(s[0]), detail: settingsTab[s[0]] ? tr("Settings", "设置") : tr("Side panel", "侧边面板"),
      run: () => open(s[0]),
    })) };

  // Live top-bar Context & Prefix Cache Ring Pill + Popover (C99 Native ABI + Offline SSD Stack).
  (() => {
    const pill = $("ctx-pill");
    const popover = $("ctx-popover");
    if (!pill || !popover) return;
    let lastData = null;
    let refreshTimer = null;
    let focusDraft = "";
    const fmtTtl = (seconds) => {
      const sec = Math.max(0, Math.round(Number(seconds || 0)));
      if (sec >= 3600) return `${Math.floor(sec / 3600)}h ${Math.floor((sec % 3600) / 60)}m`;
      if (sec >= 60) return `${Math.floor(sec / 60)}m ${sec % 60}s`;
      return `${sec}s`;
    };
    const closePopover = () => {
      popover.hidden = true;
      pill.setAttribute("aria-expanded", "false");
    };
    const drawPill = (data) => {
      if (!data?.breakdown) {
        pill.hidden = true;
        closePopover();
        return;
      }
      const bd = data.breakdown;
      const hasWindow = Number(bd.window_tokens || 0) > 0;
      const pct = hasWindow
        ? Math.min(100, Math.max(0, Number(bd.effective_used_percent || bd.used_percent || 0)))
        : 35;
      const radius = 6.5;
      const circumference = 2 * Math.PI * radius;
      const dashOffset = circumference * (1 - pct / 100);
      const rot = String(bd.rot_risk_level || "clean");
      const isHot = bd.cache_state === "hot";
      const usedLabel = shortTok(bd.used_tokens);
      const winLabel = hasWindow ? shortTok(bd.effective_window_tokens || bd.window_tokens) : "";
      pill.classList.remove("rot-clean", "rot-watch", "rot-high", "win-unset");
      pill.classList.add(`rot-${rot}`);
      if (!hasWindow) pill.classList.add("win-unset");
      pill.hidden = false;
      pill.title = (bd.preview ? "Pre-turn baseline · " : "") + `${bd.used_tokens.toLocaleString()} tokens`
        + (hasWindow
          ? ` / ${bd.window_tokens.toLocaleString()} (${bd.used_percent}%)`
          : " · Context window unset (set in Settings → Models)")
        + ` · Cache ${isHot ? "HOT" : "COLD"} · Engine: ${bd.core_engine || "python-fallback"}`;
      const svgNS = "http://www.w3.org/2000/svg";
      const svg = document.createElementNS(svgNS, "svg");
      svg.setAttribute("class", "ctx-pill-ring");
      svg.setAttribute("viewBox", "0 0 16 16");
      svg.setAttribute("aria-hidden", "true");
      const track = document.createElementNS(svgNS, "circle");
      track.setAttribute("class", "ctx-pill-track");
      track.setAttribute("cx", "8");
      track.setAttribute("cy", "8");
      track.setAttribute("r", String(radius));
      const arc = document.createElementNS(svgNS, "circle");
      arc.setAttribute("class", "ctx-pill-arc");
      arc.setAttribute("cx", "8");
      arc.setAttribute("cy", "8");
      arc.setAttribute("r", String(radius));
      arc.setAttribute("stroke-dasharray", circumference.toFixed(2));
      arc.setAttribute("stroke-dashoffset", dashOffset.toFixed(2));
      svg.append(track, arc);
      const readout = el("span", "", winLabel ? `${usedLabel} / ${winLabel}` : usedLabel);
      const cacheTag = el("span", `ctx-pill-tag ${isHot ? "hot" : "cold"}`, isHot ? "HOT" : "COLD");
      pill.replaceChildren(svg, readout, cacheTag);
    };
    const updateConfig = async (key, value, warnOnHot = false) => {
      if (!view.session) {
        await post("context-defaults", { key, value });
        await refresh(true);
        if (settingsHost?.isConnected && settingsHost.closest("dialog")?.open && settingsKey === "compaction") {
          render("compaction", settingsHost);
        }
        return;
      }
      if (warnOnHot && lastData?.breakdown?.cache_state === "hot") {
        toast("Heads up: changing prompt or thinking settings while HOT invalidates the active GPU prefix cache.");
      }
      const res = await api(`/api/sessions/${view.session}/config`, { key, value });
      if (res?.state) setState(res.state);
      await refresh(true);
      if (settingsHost?.isConnected && settingsHost.closest("dialog")?.open && settingsKey === "compaction") {
        render("compaction", settingsHost);
      }
    };
    const drawPopover = (data) => {
      if (!data?.breakdown) return;
      const bd = data.breakdown;
      const sid = view.session;
      const hasWindow = Number(bd.window_tokens || 0) > 0;
      const denom = Math.max(1, Number(bd.window_tokens || bd.used_tokens || 1));
      const segPct = (tok) => `${Math.min(100, (Number(tok || 0) * 100) / denom).toFixed(2)}%`;
      const rot = String(bd.rot_risk_level || "clean");
      const rotText = rot === "high" ? "Rot risk" : rot === "watch" ? "Watch" : "Clean";
      const engineLabel = bd.core_engine === "c99-native" ? "C99 Native" : "Python";
      const isHot = bd.cache_state === "hot";
      const head = el("div", "ctx-pop-head");
      const titleBox = el("div", "ctx-pop-title", "Context");
      const engineBadge = el("span", `ctx-badge ctx-has-tip ${bd.core_engine === "c99-native" ? "native" : ""}`,
        engineLabel);
      engineBadge.title = bd.core_engine === "c99-native"
        ? `Powered by compiled ISO C99 shared library (freehand_core.dll) via ABI v${bd.core_abi_version || 3} (MISRA-C:2023 + BSS canaries).`
        : "Running in pure-Python standard-library fallback mode.";
      const rotBadge = el("span", `ctx-badge ctx-has-tip rot-${rot}`,
        `${rotText} · ${bd.noise_ratio_pct ?? 0}% noise`);
      rotBadge.title = "Context Rot health indicator based on effective window load and tool/reasoning noise ratio.";
      titleBox.append(engineBadge);
      head.append(titleBox, rotBadge);

      const meter = el("div", "ctx-pop-meter");
      const pctText = el("span", "ctx-pop-pct ctx-has-tip", hasWindow ? `${bd.used_percent ?? 0}%` : "Window unset");
      pctText.title = hasWindow
        ? `Used ${bd.used_tokens.toLocaleString()} of ${bd.window_tokens.toLocaleString()} nominal window tokens (${bd.effective_used_percent ?? 0}% of effective cap).`
        : "This model did not report a context window size. Set Override context_window in Settings → Models to enable % metering.";
      const tokText = el("span", "ctx-pop-note", hasWindow
        ? `${shortTok(bd.used_tokens)} / ${shortTok(bd.window_tokens)} (cap ${shortTok(bd.effective_window_tokens)})`
        : `${shortTok(bd.used_tokens)} tokens`);
      meter.append(pctText, tokText);

      const bar = el("div", "ctx-pop-bar");
      const mkSeg = (cls, tok, tip) => {
        const s = el("span", `ctx-pop-seg ${cls}`);
        s.style.width = segPct(tok);
        s.title = `${tip}: ${Number(tok || 0).toLocaleString()} tokens`;
        return s;
      };
      bar.append(
        mkSeg("ctx-seg-sys", bd.system_tokens, "System prompt"),
        mkSeg("ctx-seg-msg", bd.messages_tokens, "Messages"),
        mkSeg("ctx-seg-tool", (bd.tool_calls_tokens || 0) + (bd.tool_outputs_tokens || 0), "Tools & outputs"),
        mkSeg("ctx-seg-reason", bd.reasoning_tokens, "Reasoning"),
      );

      const grid = el("div", "ctx-pop-grid");
      const addRow = (dotColor, k, v, tip) => {
        const r = el("div", "ctx-pop-row");
        if (tip) r.title = tip;
        const left = el("span", `ctx-pop-key${tip ? " ctx-has-tip" : ""}`);
        if (dotColor) {
          const d = el("span", "ctx-dot");
          d.style.background = dotColor;
          left.append(d);
        }
        left.append(document.createTextNode(k));
        r.append(left, el("span", "ctx-pop-val", v));
        grid.append(r);
      };
      addRow("#8b5cf6", "System prompt", shortTok(bd.system_tokens),
        `Static runtime prompt and bash tool schema (${Number(bd.system_tokens || 0).toLocaleString()} tokens). Pinned at stack index 0 for KV cache reuse.`);
      addRow("#3b82f6", "Messages", shortTok(bd.messages_tokens),
        `User and assistant conversation messages (${Number(bd.messages_tokens || 0).toLocaleString()} tokens).`);
      addRow("#f59e0b", "Tools & outputs",
        shortTok((bd.tool_calls_tokens || 0) + (bd.tool_outputs_tokens || 0)),
        `Command calls (${Number(bd.tool_calls_tokens || 0).toLocaleString()}) plus cleaned tool outputs (${Number(bd.tool_outputs_tokens || 0).toLocaleString()} tokens).`);
      addRow("#10b981", "Reasoning", shortTok(bd.reasoning_tokens),
        `Model thinking traces retained in the transcript (${Number(bd.reasoning_tokens || 0).toLocaleString()} tokens).`);
      if (hasWindow) {
        addRow("var(--muted)", "Free headroom", shortTok(bd.free_tokens),
          `Remaining tokens before hitting the model's nominal context window (${Number(bd.free_tokens || 0).toLocaleString()} tokens).`);
      }

      const capRow = el("div", "ctx-pop-ctrl");
      const capLabel = el("span", "ctx-pop-key ctx-has-tip", "Effective cap");
      capLabel.title = "Target working window cap (e.g., 40% like Claude Code) to reduce Context Rot and guide Smart Cold Reload.";
      capRow.append(capLabel);
      const capSel = el("select");
      capSel.title = capLabel.title;
      for (const [val, txt] of [[100, "100% Full"], [50, "50% Half"], [40, "40% Claude-Code"], [25, "25% Lean"]]) {
        const opt = el("option", "", txt);
        opt.value = String(val);
        opt.selected = Number(bd.effective_cap_pct || 100) === val;
        capSel.append(opt);
      }
      capSel.addEventListener("change", () => guard(() => updateConfig("effective_context_pct", Number(capSel.value)))());
      capRow.append(capSel);

      const modeRow = el("div", "ctx-pop-ctrl");
      const modeLabel = el("span", "ctx-pop-key ctx-has-tip", "Prompt mode");
      modeLabel.title = "Agentic Full (frontier models, default), Compact Agent (~140t + bash for 3B–14B), or Direct Chat (0-tool clean chat like Unsloth).";
      modeRow.append(modeLabel);
      const modeSel = el("select");
      modeSel.title = modeLabel.title;
      for (const [mVal, mTxt] of [["agentic_full", "Agentic Full"], ["compact_agent", "Compact Agent (~140t)"], ["direct_chat", "Direct Chat (0-tool)"]]) {
        const opt = el("option", "", mTxt);
        opt.value = mVal;
        opt.selected = String(bd.prompt_mode || "agentic_full") === mVal;
        modeSel.append(opt);
      }
      modeSel.addEventListener("change", () => guard(() => updateConfig("prompt_mode", modeSel.value, true))());
      modeRow.append(modeSel);

      const spiderRow = el("div", "ctx-pop-ctrl");
      const spiderLabel = el("span", "ctx-pop-key ctx-has-tip", "Spider cutoff");
      spiderLabel.title = "3-Layer Virtual Context Spider Chain cutoff: Auto selects Strict (0.45) for compact <=8B models and Balanced (0.30) for Frontier/multi-GPU models.";
      spiderRow.append(spiderLabel);
      const spiderSel = el("select");
      spiderSel.title = spiderLabel.title;
      for (const [sVal, sTxt] of [
        ["auto", "Auto (Model-aware)"],
        ["strict", "Strict (Small <=8B)"],
        ["balanced", "Balanced (Frontier)"],
        ["deep", "Deep (3-hop)"],
      ]) {
        const opt = el("option", "", sTxt);
        opt.value = sVal;
        opt.selected = String(bd.spider_preset || "auto") === sVal;
        spiderSel.append(opt);
      }
      spiderSel.addEventListener("change", () => guard(() => updateConfig("spider_preset", spiderSel.value, true))());
      spiderRow.append(spiderSel);

      const cacheHead = el("div", "ctx-pop-section");
      const cacheBadge = el("span", `ctx-pill-tag ctx-has-tip ${isHot ? "hot" : "cold"}`,
        isHot ? `HOT · ${fmtTtl(bd.ttl_remaining_s)}` : "COLD · $0 bust");
      cacheBadge.title = isHot
        ? "Provider GPU KV prefix cache is HOT. Avoid mid-prefix edits until TTL expires or break-even is <= 4 turns."
        : "Provider prefix cache is COLD or expired. Safe to run Smart Cold Reload, Mask, or Prune with $0 cache-bust penalty.";
      cacheHead.append(el("span", "", "Prefix Cache & SSD Stack"), cacheBadge);

      const cacheGrid = el("div", "ctx-pop-grid");
      const addCacheRow = (k, v, tip) => {
        const r = el("div", "ctx-pop-row");
        if (tip) r.title = tip;
        r.append(el("span", `ctx-pop-key${tip ? " ctx-has-tip" : ""}`, k), el("span", "ctx-pop-val", v));
        cacheGrid.append(r);
      };
      addCacheRow("Cache hit rate", `${bd.cache_hit_pct ?? 0}% (${shortTok(bd.cached_tokens)} read)`,
        "Share of prompt input tokens served directly from provider KV prefix cache instead of full prefill.");
      addCacheRow("Cache writes / saved",
        `${shortTok(bd.cache_write_tokens)} · $${Number(bd.cache_saved_usd || 0).toFixed(4)}`,
        "Tokens written into prompt cache and estimated USD saved relative to uncached input token pricing.");
      const ssd = bd.ssd_bridge || {};
      addCacheRow("SSD → Bridge → GPU",
        `${ssd.block_count || 0} blk (${size((ssd.index_bytes || 0) + (ssd.data_bytes || 0))}) · ${ssd.staged_count || 0} GPU / ${ssd.archived_count || 0} SSD`,
        "Content-addressed FHBI v1 Key-Value SSD Block Store cloning blocks while HOT for fast selective Pre-Buffer Bridge staging on COLD resumes.");
      const vc = bd.vctx || {};
      addCacheRow("Virtual Context (3-Layer)",
        `${shortTok(vc.virtual_tokens || 0)} (${vc.page_count || 0}p) · L1:${vc.l1_gpu_pages || 0} / L3:${vc.l3_ssd_pages || 0} · ${vc.effective_preset || "auto"} >=${vc.min_reliability_pct ?? 30}%`,
        `3-Layer Virtual Context MMU (C99 ABI v${bd.core_abi_version || 3}): L3 NVMe/SSD (up to 4,096 pages / 2M+ tok) <-> L2 Spider (${vc.spider_links || 0} links) <-> L1 GPU (${vc.hardware_tier || "adaptive"}).`);

      const ttlRow = el("div", "ctx-pop-ctrl");
      const ttlLabel = el("span", "ctx-pop-key ctx-has-tip", "Cache TTL");
      ttlLabel.title = "Ephemeral prompt-cache lifetime: 5 min (1.25x write) for rapid turns, or 1 hour (2.0x write) for slower pauses.";
      ttlRow.append(ttlLabel);
      const ttlSel = el("select");
      ttlSel.title = ttlLabel.title;
      for (const [val, txt] of [["5m", "5 min (1.25x write)"], ["1h", "1 hour (2.0x write)"]]) {
        const opt = el("option", "", txt);
        opt.value = val;
        opt.selected = String(bd.cache_ttl || "5m") === val;
        ttlSel.append(opt);
      }
      ttlSel.addEventListener("change", () => guard(() => updateConfig("cache_ttl", ttlSel.value))());
      ttlRow.append(ttlSel);

      const thinkLabel = el("label", "ctx-pop-toggle");
      thinkLabel.title = "Keep reasoning blocks in the sent prefix to maximize KV cache reuse; turning off saves tokens after COLD resets.";
      thinkLabel.append(el("span", "ctx-pop-key ctx-has-tip", "Preserve thinking in prefix"));
      const thinkBox = el("input");
      thinkBox.type = "checkbox";
      thinkBox.checked = bd.preserve_thinking !== false;
      thinkBox.addEventListener("change", () => guard(() => updateConfig("keep_reasoning_items", thinkBox.checked, true))());
      thinkLabel.append(thinkBox);

      const autoOffloadLabel = el("label", "ctx-pop-toggle");
      autoOffloadLabel.title = "Automatically page out bulky older bash outputs to L3 SSD when cache is COLD with >=60% noise or L1 reaches >=75%.";
      autoOffloadLabel.append(el("span", "ctx-pop-key ctx-has-tip", "Auto-offload L1 → L3 SSD"));
      const autoOffloadBox = el("input");
      autoOffloadBox.type = "checkbox";
      autoOffloadBox.checked = Boolean(bd.auto_vctx_offload);
      autoOffloadBox.addEventListener("change", () => guard(() => updateConfig("auto_vctx_offload", autoOffloadBox.checked, true))());
      autoOffloadLabel.append(autoOffloadBox);

      const focusInput = el("input", "ctx-pop-focus");
      focusInput.type = "text";
      focusInput.placeholder = "Focus keywords for Smart Cold Reload (optional)…";
      focusInput.title = "Optional space-separated keywords matched against each frame's C99 64-bit Bloom signature during Smart Cold Reload.";
      focusInput.value = focusDraft;
      focusInput.addEventListener("input", () => { focusDraft = focusInput.value; });

      const actions = el("div", "ctx-pop-actions");
      const btnBridge = button("Stage Pre-Buffer Bridge", async () => {
        const res = await post("ssd-bridge-stage", { confirm: true, focus: focusDraft, keep_recent: 4 }, sid);
        const pctSaved = res.plan_report?.saved_percent ?? 0;
        toast(res.archived_items
          ? `Bridged [${(res.staged_ids || []).join(", ")}] to GPU · archived ${res.archived_items} blocks (${pctSaved}% saved).`
          : "All blocks cloned on SSD and already fit inside Pre-Buffer budget.");
        if (res.context) { lastData = res.context; drawPill(res.context); drawPopover(res.context); }
      }, "ink");
      btnBridge.title = "Clone all blocks to SSD (FHBI v1), stage Block #1 + keyword matches + recent tail through the C99 Pre-Buffer Bridge, and archive unselected blocks as 1-click restorable SSD pointers.";
      const btnMask = button("Mask older outputs", async () => {
        const res = await post("context-mask", { confirm: true, keep_recent: 6, min_chars: 400 }, sid);
        toast(`Masked ${res.masked_items || 0} outputs (${(res.saved_chars || 0).toLocaleString()} chars saved).`);
        if (res.context) { lastData = res.context; drawPill(res.context); drawPopover(res.context); }
      });
      btnMask.title = "Replace bulky tool outputs older than the last 6 items with 1-line placeholders (raw output remains archived in log/outputs/).";
      const btnPrune = button("Prune bulky", async () => {
        const res = await post("context-prune", { confirm: true, max_chars: 4000, keep_recent: 4 }, sid);
        toast(`Pruned ${res.pruned_items || 0} outputs.`);
        if (res.context) { lastData = res.context; drawPill(res.context); drawPopover(res.context); }
      });
      btnPrune.title = "Truncate oversized older tool outputs above 4,000 characters while keeping the last 4 turns intact.";
      const btnSettings = button("SSD Block Grid…", () => { closePopover(); open("compaction"); });
      btnSettings.title = "Open Settings → Context for the clickable 3-Layer Virtual Context & SSD Block Grid (#1..#N), per-page L3 restore, handoff brief, and compaction settings.";
      actions.append(btnBridge, btnMask, btnPrune, btnSettings);

      if (!sid) {
        const preNote = el("div", "ctx-pop-note",
          "Pre-turn baseline: choose Prompt mode, Spider cutoff, Effective cap, and Cache TTL before Turn 1.");
        const openCtx = button("Context settings…", () => { closePopover(); open("compaction"); });
        popover.replaceChildren(
          head, meter, bar, grid, capRow, modeRow, spiderRow,
          el("div", "ctx-pop-sep"),
          ttlRow, thinkLabel, autoOffloadLabel,
          el("div", "ctx-pop-sep"),
          preNote, openCtx,
        );
        return;
      }
      popover.replaceChildren(
        head, meter, bar, grid, capRow, modeRow, spiderRow,
        el("div", "ctx-pop-sep"),
        cacheHead, cacheGrid, ttlRow, thinkLabel, autoOffloadLabel,
        el("div", "ctx-pop-sep"),
        focusInput, actions,
      );
    };
    const refresh = async (redrawOpen = false) => {
      try {
        const data = view.session
          ? await request("context-breakdown", {}, view.session)
          : await request("context-preview", view.next?.model ? { model: view.next.model } : {});
        lastData = data;
        drawPill(data);
        if (!popover.hidden || redrawOpen) drawPopover(data);
      } catch {
        // Ignore transient disconnect/session-switch races.
      }
    };
    pill.addEventListener("click", (event) => {
      event.stopPropagation();
      if (!popover.hidden) { closePopover(); return; }
      popover.hidden = false;
      pill.setAttribute("aria-expanded", "true");
      if (lastData) drawPopover(lastData);
      refresh(true);
    });
    document.addEventListener("click", (event) => {
      if (!popover.hidden && !popover.contains(event.target) && !pill.contains(event.target)) closePopover();
    });
    document.addEventListener("keydown", (event) => {
      if (event.key === "Escape" && !popover.hidden) closePopover();
    });
    addEventListener("freehand-state", () => {
      clearTimeout(refreshTimer);
      refreshTimer = setTimeout(() => refresh(false), 250);
    });
    setTimeout(() => refresh(false), 300);
    window.freehandContextPopover = { refresh, close: closePopover };
  })();

  applyAppearance();
  syncKeys();
  // Hydrate persisted resource toast rate-limit settings once on startup.
  request("resource-status", {}).then((res) => {
    const cfg = res?.config;
    if (cfg && typeof window.freehandSetResourceToastPrefs === "function") {
      window.freehandSetResourceToastPrefs({
        enabled: cfg.resource_toast_enabled !== false,
        maxCount: Number(cfg.resource_toast_max_count || 1),
        window: String(cfg.resource_toast_window || "hour"),
      });
    }
  }).catch(() => {});
})();
