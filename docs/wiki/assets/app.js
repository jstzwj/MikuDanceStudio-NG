/* MikuDanceStudio NG — RHI developer reference client.
   Vanilla JS, no dependencies. Data comes from data/rhi-api.js. */
(function () {
  "use strict";

  const API = window.RHI_API;
  if (!API) {
    document.getElementById("main-content").textContent =
      "缺少 data/rhi-api.js。请先运行 python3 docs/wiki/tools/gen_rhi_docs.py。";
    return;
  }

  const TYPES = API.types;
  const GROUPS = API.groups;
  const GROUP_BY_ID = Object.fromEntries(GROUPS.map((group) => [group.id, group]));
  const FUNCTIONS = Object.fromEntries(API.functions.map((fn) => [fn.id, fn]));
  const CONSTANTS = Object.fromEntries(API.constants.map((item) => [item.id, item]));
  const COLLAPSE_KEY = "rhiWiki.collapsed";
  const THEME_KEY = "rhiWiki.theme";

  const $ = (selector, root) => (root || document).querySelector(selector);
  const $$ = (selector, root) => Array.from((root || document).querySelectorAll(selector));

  /* ------------------------------------------------------------------ */
  /* Utilities                                                          */
  /* ------------------------------------------------------------------ */

  function esc(value) {
    return String(value == null ? "" : value)
      .replace(/&/g, "&amp;")
      .replace(/</g, "&lt;")
      .replace(/>/g, "&gt;")
      .replace(/"/g, "&quot;")
      .replace(/'/g, "&#39;");
  }

  function inline(value) {
    const text = String(value == null ? "" : value);
    const parts = text.split(/(`[^`]+`)/g);
    let out = "";
    for (const part of parts) {
      if (part.length > 2 && part.startsWith("`") && part.endsWith("`")) {
        out += `<code class="inline-code">${esc(part.slice(1, -1))}</code>`;
      } else {
        let chunk = esc(part);
        chunk = chunk.replace(/\*\*([^*]+)\*\*/g, "<strong>$1</strong>");
        chunk = chunk.replace(
          /\[([^\]]+)\]\((https?:\/\/[^)\s]+)\)/g,
          '<a href="$2" target="_blank" rel="noopener">$1</a>'
        );
        out += chunk;
      }
    }
    return out;
  }

  const CPP_KEYWORDS = new Set(
    (
      "alignas alignof asm auto bool break case catch char class const constexpr consteval " +
      "constexpr continue decltype default delete do double else enum explicit export extern " +
      "false final float for friend if inline int long mutable namespace noexcept nullptr " +
      "operator override private protected public register return short signed sizeof static " +
      "static_assert struct switch template this throw true try typedef typename union unsigned " +
      "using virtual void volatile wchar_t while"
    ).split(" ")
  );
  const CPP_TYPES = new Set(
    (
      "std string vector array optional function shared_ptr unique_ptr make_shared size_t " +
      "uint8_t uint16_t uint32_t uint64_t int8_t int16_t int32_t int64_t intptr_t uintptr_t " +
      "FILE HRESULT BOOL DWORD D3DMATRIX D3DLIGHT9 D3DMATERIAL9 D3DVIEWPORT9 D3DFORMAT " +
      "TextureFormat Device SceneRenderer RenderFrame Handle ModelPipeline ShaderPipeline"
    ).split(" ")
  );

  function highlightCpp(source) {
    const code = String(source == null ? "" : source);
    const pattern =
      /(\/\/[^\n]*|\/\*[\s\S]*?\*\/)|("(?:\\.|[^"\\])*"|'(?:\\.|[^'\\])*')|\b(0[xX][0-9a-fA-F]+|\d+(?:\.\d+)?(?:[eE][+-]?\d+)?[uUlLfF]*)\b|\b([A-Za-z_][A-Za-z0-9_]*)\b/g;
    let out = "";
    let last = 0;
    let match;
    while ((match = pattern.exec(code))) {
      out += esc(code.slice(last, match.index));
      if (match[1]) {
        out += `<span class="tok-com">${esc(match[1])}</span>`;
      } else if (match[2]) {
        out += `<span class="tok-str">${esc(match[2])}</span>`;
      } else if (match[3]) {
        out += `<span class="tok-num">${esc(match[3])}</span>`;
      } else {
        const word = match[4];
        if (CPP_KEYWORDS.has(word)) out += `<span class="tok-key">${esc(word)}</span>`;
        else if (CPP_TYPES.has(word)) out += `<span class="tok-type">${esc(word)}</span>`;
        else out += esc(word);
      }
      last = match.index + match[0].length;
    }
    out += esc(code.slice(last));
    return out;
  }

  let codeSequence = 0;
  function codeBlock(code, label) {
    const id = `code-${++codeSequence}`;
    return `<div class="code-block">
      <div class="code-head"><span class="lang">${esc(label || "cpp")}</span><button class="copy-button" type="button" data-copy="${id}">复制</button></div>
      <pre id="${id}"><code>${highlightCpp(code)}</code></pre>
    </div>`;
  }

  function highlightInlineCode(text) {
    return `<code>${highlightCpp(text)}</code>`;
  }

  // Keep "::" readable in the address bar while still encoding '#', '|' and
  // other characters used by overloaded function ids.
  function encodeKey(value) {
    return encodeURIComponent(value).replace(/%3A/gi, ":");
  }
  function typeHref(key) {
    return `#/type/${encodeKey(key)}`;
  }
  function groupHref(id) {
    return `#/group/${encodeKey(id)}`;
  }
  function groupFunctionsHref(id) {
    return `#/group/${encodeKey(id)}/functions`;
  }
  function fnHref(id) {
    return `#/fn/${encodeKey(id)}`;
  }
  function constHref(id) {
    return `#/const/${encodeKey(id)}`;
  }

  function kindClass(kind) {
    return `kind-${kind || "struct"}`;
  }

  function firstSentence(text) {
    if (!text) return "";
    const match = String(text).match(/^.*?[。.!?](\s|$)/);
    return (match ? match[0] : text).trim();
  }

  function memberCount(record) {
    return (record.members || []).length + (record.values || []).length;
  }

  function groupOf(record) {
    return GROUP_BY_ID[record.group] || null;
  }

  function shortcutGlyph() {
    return '<span class="kbd">/</span>';
  }

  function docCell(doc) {
    return doc ? inline(doc) : '<span class="doc-empty">—</span>';
  }

  function relLink(record, label) {
    if (!record) return `<span class="related-link missing">${esc(label)}</span>`;
    return `<a class="related-link" href="${typeHref(record.key)}">${esc(record.name)}</a>`;
  }

  /* ------------------------------------------------------------------ */
  /* Sidebar                                                            */
  /* ------------------------------------------------------------------ */

  function loadCollapsed() {
    try {
      const value = JSON.parse(localStorage.getItem(COLLAPSE_KEY) || "[]");
      return new Set(Array.isArray(value) ? value : []);
    } catch (error) {
      return new Set();
    }
  }

  function saveCollapsed(set) {
    try {
      localStorage.setItem(COLLAPSE_KEY, JSON.stringify(Array.from(set)));
    } catch (error) {
      /* storage may be unavailable */
    }
  }

  const collapsed = loadCollapsed();

  function renderSidebar() {
    const groupsRoot = $("#groups");
    let total = 0;
    groupsRoot.innerHTML = GROUPS.map((group) => {
      const keys = [...group.types, ...group.aliases];
      total += keys.length;
      const functionCount = group.functions.length + group.constants.length;
      const isCollapsed = collapsed.has(group.id);
      const items = keys
        .map((key) => {
          const record = TYPES[key];
          if (!record) return "";
          return `<li><a href="${typeHref(key)}" data-type-key="${esc(key)}" title="${esc(record.key)}">
            <span class="k-dot" style="color:var(--kind-${esc(record.kind)})"></span>
            <span class="label">${esc(record.name)}</span>
          </a></li>`;
        })
        .join("");
      const functionLink = functionCount
        ? `<a class="group-functions" href="${groupFunctionsHref(group.id)}" data-group-functions="${esc(group.id)}">
             <span class="fx">FN</span><span>函数与常量</span><span style="margin-left:auto">${functionCount}</span>
           </a>`
        : "";
      return `<div class="group${isCollapsed ? " collapsed" : ""}" data-group="${esc(group.id)}">
        <button class="group-toggle" type="button" aria-expanded="${!isCollapsed}">
          <svg class="chev" viewBox="0 0 24 24" fill="none" aria-hidden="true"><path d="m6 9 6 6 6-6" stroke="currentColor" stroke-width="2" stroke-linecap="round" stroke-linejoin="round"/></svg>
          <span class="g-title">${esc(group.title)}</span>
          <span class="g-count">${keys.length}</span>
        </button>
        <ul class="group-list">${items}</ul>
        ${functionLink}
      </div>`;
    }).join("");
    $("#type-count").textContent = String(total);

    groupsRoot.addEventListener("click", (event) => {
      const toggle = event.target.closest(".group-toggle");
      if (!toggle) return;
      const group = toggle.closest(".group");
      const collapsedNow = group.classList.toggle("collapsed");
      toggle.setAttribute("aria-expanded", String(!collapsedNow));
      if (collapsedNow) collapsed.add(group.dataset.group);
      else collapsed.delete(group.dataset.group);
      saveCollapsed(collapsed);
    });
  }

  function setActiveNav(route) {
    $$(".sidebar .active").forEach((node) => node.classList.remove("active"));
    $$(".group.active").forEach((node) => node.classList.remove("active"));
    $(".nav-overview").classList.toggle("active", route.name === "overview");

    if (route.name === "type") {
      const link = document.querySelector(`[data-type-key="${cssEscape(route.key)}"]`);
      if (link) {
        link.classList.add("active");
        const group = link.closest(".group");
        if (group) {
          group.classList.add("active");
          group.classList.remove("collapsed");
          const toggle = group.querySelector(".group-toggle");
          if (toggle) toggle.setAttribute("aria-expanded", "true");
        }
      }
      return;
    }
    if (route.name === "group") {
      const group = document.querySelector(`[data-group="${cssEscape(route.group)}"]`);
      if (group) group.classList.add("active");
      return;
    }
    if (route.name === "group-functions") {
      const link = document.querySelector(`[data-group-functions="${cssEscape(route.group)}"]`);
      if (link) link.classList.add("active");
      return;
    }
    if (route.name === "function" || route.name === "constant") {
      const groupId = route.record ? route.record.group : "";
      const group = document.querySelector(`[data-group="${cssEscape(groupId)}"]`);
      if (group) group.classList.add("active");
    }
  }

  function cssEscape(value) {
    if (window.CSS && CSS.escape) return CSS.escape(String(value));
    return String(value).replace(/["\\]/g, "\\$&");
  }

  /* ------------------------------------------------------------------ */
  /* Search                                                             */
  /* ------------------------------------------------------------------ */

  let searchIndex = null;
  let searchActive = -1;
  let searchItems = [];

  function buildSearchIndex() {
    if (searchIndex) return searchIndex;
    const entries = [];
    for (const record of Object.values(TYPES)) {
      entries.push({
        cat: "type",
        label: record.name,
        sub: record.key,
        href: typeHref(record.key),
        kind: record.kind,
        kindLabel: record.kindLabel,
        summary: record.summary,
      });
      for (const member of record.members) {
        entries.push({
          cat: "member",
          label: `${record.name}.${member.name}`,
          memberName: member.name,
          sub: member.signature || `${record.key} · ${member.name}`,
          href: `${typeHref(record.key)}/${encodeKey(member.anchor)}`,
          kind: "function",
          kindLabel: "成员",
          summary: member.doc,
        });
      }
    }
    for (const fn of API.functions) {
      entries.push({
        cat: "function",
        label: fn.name,
        sub: fn.signature,
        href: fnHref(fn.id),
        kind: "function",
        kindLabel: fn.kindLabel,
        summary: fn.summary,
      });
    }
    for (const constant of API.constants) {
      entries.push({
        cat: "constant",
        label: constant.name,
        sub: constant.declaration,
        href: constHref(constant.id),
        kind: "constant",
        kindLabel: "常量",
        summary: constant.summary,
      });
    }
    searchIndex = entries;
    return entries;
  }

  function scoreEntry(entry, query) {
    const label = entry.label.toLowerCase();
    const sub = (entry.sub || "").toLowerCase();
    const member = (entry.memberName || "").toLowerCase();
    if (label === query) return 120;
    if (member && member === query) return 118;
    if (label.startsWith(query)) return 100;
    if (member && member.startsWith(query)) return 96;
    if (label.includes(query)) return 80;
    if (sub.includes(query)) return 56;
    if (entry.summary && entry.summary.toLowerCase().includes(query)) return 32;
    return 0;
  }

  function openSearch() {
    const box = $("#search-results");
    box.hidden = false;
    $("#search-input").setAttribute("aria-expanded", "true");
  }

  function closeSearch() {
    const box = $("#search-results");
    box.hidden = true;
    $("#search-input").setAttribute("aria-expanded", "false");
    searchActive = -1;
  }

  function renderSearchResults() {
    const input = $("#search-input");
    const box = $("#search-results");
    const query = input.value.trim().toLowerCase();
    if (!query) {
      box.innerHTML = `<div class="search-empty">输入类型、成员或函数名开始搜索</div>`;
      searchItems = [];
      searchActive = -1;
      openSearch();
      return;
    }
    const entries = buildSearchIndex();
    const scored = [];
    for (const entry of entries) {
      const score = scoreEntry(entry, query);
      if (score > 0) scored.push({ entry, score });
    }
    scored.sort((a, b) => b.score - a.score || a.entry.label.localeCompare(b.entry.label));

    const categories = [
      { cat: "type", title: "类型" },
      { cat: "member", title: "成员" },
      { cat: "function", title: "函数" },
      { cat: "constant", title: "常量" },
    ];
    let html = "";
    let count = 0;
    searchItems = [];
    for (const category of categories) {
      const items = scored.filter((item) => item.entry.cat === category.cat).slice(0, 12);
      if (!items.length) continue;
      html += `<div class="search-group-title">${category.title}</div>`;
      for (const item of items) {
        const entry = item.entry;
        const index = searchItems.length;
        searchItems.push(entry);
        html += `<a class="search-item" role="option" href="${entry.href}" data-index="${index}">
          <span class="si-main">${esc(entry.label)}</span>
          <span class="si-sub">${esc(entry.sub || "")}</span>
          <span class="kind-pill si-kind ${kindClass(entry.kind)}">${esc(entry.kindLabel || "")}</span>
        </a>`;
        count += 1;
      }
    }
    if (!count) {
      html = `<div class="search-empty">没有找到 “${esc(input.value.trim())}”</div>`;
      searchActive = -1;
    } else {
      searchActive = 0;
      updateSearchActive();
    }
    box.innerHTML = html;
    openSearch();
  }

  function updateSearchActive() {
    const items = $$(".search-item", $("#search-results"));
    items.forEach((item, index) => {
      const active = index === searchActive;
      item.classList.toggle("active", active);
      item.setAttribute("aria-selected", String(active));
      if (active) item.scrollIntoView({ block: "nearest" });
    });
  }

  function moveSearchActive(delta) {
    if (!searchItems.length) return;
    searchActive = (searchActive + delta + searchItems.length) % searchItems.length;
    updateSearchActive();
  }

  function chooseSearchActive() {
    if (searchActive < 0 || !searchItems.length) return;
    const entry = searchItems[searchActive];
    closeSearch();
    location.hash = entry.href.slice(1);
    $("#search-input").value = "";
  }

  function setupSearch() {
    const input = $("#search-input");
    input.addEventListener("input", renderSearchResults);
    input.addEventListener("focus", () => {
      if (input.value.trim()) renderSearchResults();
      else renderSearchResults();
    });
    input.addEventListener("keydown", (event) => {
      if (event.key === "Escape") {
        closeSearch();
        input.blur();
      } else if (event.key === "ArrowDown") {
        event.preventDefault();
        moveSearchActive(1);
      } else if (event.key === "ArrowUp") {
        event.preventDefault();
        moveSearchActive(-1);
      } else if (event.key === "Enter") {
        event.preventDefault();
        chooseSearchActive();
      }
    });
    document.addEventListener("click", (event) => {
      if (!event.target.closest(".search")) closeSearch();
    });
    document.addEventListener("keydown", (event) => {
      const tag = (event.target.tagName || "").toLowerCase();
      const typing =
        tag === "input" || tag === "textarea" || event.target.isContentEditable;
      if (!typing && (event.key === "/" || ((event.metaKey || event.ctrlKey) && event.key === "k"))) {
        event.preventDefault();
        input.focus();
        input.select();
      }
    });
  }

  /* ------------------------------------------------------------------ */
  /* Shared rendering helpers                                          */
  /* ------------------------------------------------------------------ */

  function pageFooter(extra) {
    return `<footer class="page-footer">
      <span>MikuDanceStudio NG · RHI 开发者参考 ${extra ? "· " + esc(extra) : ""}</span>
      <span><a href="${API.repo}/blob/main/docs/wiki/README.md" target="_blank" rel="noopener">维护说明</a> · 生成器 <code>docs/wiki/tools/gen_rhi_docs.py</code></span>
    </footer>`;
  }

  function breadcrumb(items) {
    return `<nav class="breadcrumb" aria-label="面包屑">${items
      .map((item, index) => {
        const node = item.href
          ? `<a href="${item.href}">${esc(item.label)}</a>`
          : `<span>${esc(item.label)}</span>`;
        return index ? `<span class="sep">/</span>${node}` : node;
      })
      .join("")}</nav>`;
  }

  function kindPill(record) {
    return `<span class="kind-pill ${kindClass(record.kind)}">${esc(record.kindLabel)}</span>`;
  }

  function typeCard(record) {
    return `<a class="type-card" href="${typeHref(record.key)}">
      <div class="tc-head"><span class="kind-pill ${kindClass(record.kind)}">${esc(record.kindLabel)}</span></div>
      <div class="tc-name">${esc(record.name)}</div>
      <div class="tc-desc">${inline(record.summary)}</div>
      <div class="tc-foot">${esc(record.headerName)} <span>· L${record.line}</span></div>
    </a>`;
  }

  function functionRow(record) {
    return `<a class="function-row" href="${record.kind === "constant" ? constHref(record.id) : fnHref(record.id)}">
      <span class="fr-name">${esc(record.name)}</span>
      <span class="fr-summary">${inline(firstSentence(record.summary))}</span>
      <span class="fr-arrow" aria-hidden="true">→</span>
    </a>`;
  }

  function paramTable(params) {
    if (!params || !params.length) return "";
    return `<div class="param-table"><table>
      <thead><tr><th>参数</th><th>类型</th><th>默认值</th></tr></thead>
      <tbody>${params
        .map(
          (param) => `<tr>
            <td class="name"><code>${esc(param.name || "—")}</code></td>
            <td class="type"><code>${esc(param.type)}</code></td>
            <td class="default">${param.default ? `<code>${esc(param.default)}</code>` : "—"}</td>
          </tr>`
        )
        .join("")}</tbody>
    </table></div>`;
  }

  function memberTags(member) {
    const tags = [];
    if (member.kind === "method" && member.name.startsWith("~")) tags.push("析构");
    else if (member.kind === "method" && member.name.startsWith("operator")) tags.push("运算符");
    if (member.template) tags.push("模板");
    if (member.pure) tags.push("纯虚");
    if (member.static) tags.push("static");
    if (member.explicit) tags.push("explicit");
    if (member.returnType && member.kind === "method" && !member.name.startsWith("~") && !member.name.startsWith("operator"))
      tags.push(`→ ${member.returnType}`);
    return tags.map((tag) => `<span class="mini-tag">${esc(tag)}</span>`).join("");
  }

  function renderMethod(member) {
    const doc = member.doc ? `<div class="method-doc">${inline(member.doc)}</div>` : "";
    const call = member.callable
      ? `<div class="call-label">调用形式</div>${codeBlock(member.call, "cpp")}`
      : "";
    return `<details class="method" id="${esc(member.anchor)}">
      <summary>
        <span class="method-sig">${highlightCpp(member.signature)}</span>
        <span class="method-tags">${memberTags(member)}</span>
      </summary>
      <div class="method-body">
        ${doc}
        ${paramTable(member.params)}
        ${call}
        <div class="small muted" style="margin-top:10px">
          <a href="${esc(member.sourceUrl)}" target="_blank" rel="noopener">头文件第 ${member.line} 行</a>
        </div>
      </div>
    </details>`;
  }

  function renderExamples(examples) {
    if (!examples || !examples.length) return "";
    return `<section class="section" id="sec-examples">
      <div class="section-head"><h2>调用方法</h2><span class="muted small">可直接改写的 C++ 示例</span></div>
      ${examples
        .map(
          (example) => `<div class="example">
            <div class="example-title">${inline(example.title || "示例")}</div>
            ${codeBlock(example.code, "cpp")}
          </div>`
        )
        .join("")}
    </section>`;
  }

  function renderNotes(notes) {
    if (!notes || !notes.length) return "";
    return `<section class="section" id="sec-notes">
      <div class="section-head"><h2>注意</h2></div>
      <ul class="note-list">${notes.map((note) => `<li>${inline(note)}</li>`).join("")}</ul>
    </section>`;
  }

  function renderSeeAlso(keys) {
    if (!keys || !keys.length) return "";
    return `<section class="section" id="sec-related">
      <div class="section-head"><h2>相关类型</h2></div>
      <div class="related-list">${keys
        .map((key) => relLink(TYPES[key], key.split("::").pop()))
        .join("")}</div>
    </section>`;
  }

  function typeDeclaration(record) {
    if (record.kind === "alias") {
      return `${record.declaration.replace(/;$/, "")};`;
    }
    const note =
      record.kind === "enum" ? "    // 枚举值见下表" : "    // 成员见下方表格";
    return `${record.declaration} {\n${note}\n};`;
  }

  function renderTypeHeader(record) {
    const group = groupOf(record);
    const parent = record.parent ? TYPES[record.parent] : null;
    const crumbs = [
      { label: "概览", href: "#/" },
      { label: group ? group.title : "API", href: group ? groupHref(group.id) : "#/" },
    ];
    if (parent) crumbs.push({ label: parent.name, href: typeHref(parent.key) });
    crumbs.push({ label: record.name });
    const chips = [
      `<span class="chip"><span class="dot"></span>${esc(record.namespace || "global")}</span>`,
      `<span class="chip"><a href="${esc(record.sourceUrl)}" target="_blank" rel="noopener">${esc(record.header)}:${record.line}</a></span>`,
    ];
    if (group)
      chips.push(`<span class="chip"><a href="${groupHref(group.id)}">${esc(group.title)}</a></span>`);
    if (record.diagnostic) chips.push(`<span class="chip warn">诊断 / 非生产路径</span>`);
    if (record.scope) chips.push(`<span class="chip">嵌套类型</span>`);
    return `${breadcrumb(crumbs)}
      <header class="page-head">
        <div class="title-row">
          <h1><code>${esc(record.name)}</code></h1>
          ${kindPill(record)}
        </div>
        <p class="page-kicker">${inline(record.summary)}</p>
        <div class="meta-row">${chips.join("")}</div>
      </header>`;
  }

  /* ------------------------------------------------------------------ */
  /* Pages                                                              */
  /* ------------------------------------------------------------------ */

  function renderTypePage(key) {
    const record = TYPES[key];
    if (!record) return null;
    const group = groupOf(record);
    const toc = [{ id: "sec-declaration", label: "声明" }];
    const fields = record.members.filter((member) =>
      ["field", "constant", "alias"].includes(member.kind)
    );
    const methods = record.members.filter((member) => member.kind === "method");
    let body = renderTypeHeader(record);

    body += `<section class="section" id="sec-declaration">
      <div class="section-head"><h2>声明</h2><span class="muted small">${esc(record.kindLabel)}</span></div>
      ${codeBlock(typeDeclaration(record), "cpp")}
      ${
        record.bases && record.bases.length
          ? `<p class="small muted" style="margin-top:10px">继承 / 实现：${record.bases
              .map((base) => `<code class="inline-code">${esc(base)}</code>`)
              .join(" ")}</p>`
          : ""
      }
      ${
        record.doc && record.doc !== record.summary
          ? `<details class="header-doc"><summary>头文件原文</summary><p>${inline(record.doc)}</p></details>`
          : ""
      }
      ${
        record.underlying
          ? `<p class="small muted" style="margin-top:10px">底层类型：<code class="inline-code">${esc(record.underlying)}</code></p>`
          : ""
      }
    </section>`;

    if (record.usage && record.usage.length) {
      body += renderExamples(record.usage);
      toc.push({ id: "sec-examples", label: "调用方法" });
    }
    if (record.values && record.values.length) {
      body += `<section class="section" id="sec-values">
        <div class="section-head"><h2>枚举值<span class="count">${record.values.length}</span></h2></div>
        <div class="table-wrap"><table>
          <thead><tr><th>枚举值</th><th>值</th><th>说明</th></tr></thead>
          <tbody>${record.values
            .map(
              (value) => `<tr>
                <td class="name"><code>${esc(value.name)}</code></td>
                <td><span class="value-pill">${esc(value.value || "—")}</span></td>
                <td class="desc">${docCell(value.doc)}</td>
              </tr>`
            )
            .join("")}</tbody>
        </table></div>
      </section>`;
      toc.push({ id: "sec-values", label: "枚举值" });
    }
    if (fields.length) {
      body += `<section class="section" id="sec-fields">
        <div class="section-head"><h2>成员变量<span class="count">${fields.length}</span></h2></div>
        <div class="table-wrap"><table>
          <thead><tr><th>名称</th><th>类型</th><th>默认值</th><th>说明</th></tr></thead>
          <tbody>${fields
            .map(
              (member) => `<tr id="${esc(member.anchor)}">
                <td class="name"><code>${esc(member.name)}</code>${
                  member.static ? ' <span class="mini-tag">static</span>' : ""
                }</td>
                <td class="type"><code>${esc(member.type || member.underlying || "")}</code></td>
                <td class="default">${member.default ? `<code>${esc(member.default)}</code>` : "—"}</td>
                <td class="desc">${docCell(member.doc)}</td>
              </tr>`
            )
            .join("")}</tbody>
        </table></div>
      </section>`;
      toc.push({ id: "sec-fields", label: "成员变量" });
    }
    if (methods.length) {
      body += `<section class="section" id="sec-methods">
        <div class="section-head"><h2>函数与方法<span class="count">${methods.length}</span></h2>
          <span class="muted small">点击展开参数与调用形式</span></div>
        <div class="method-list">${methods.map(renderMethod).join("")}</div>
      </section>`;
      toc.push({ id: "sec-methods", label: "函数与方法" });
    }
    const nested = (record.nested || []).map((nestedKey) => TYPES[nestedKey]).filter(Boolean);
    if (nested.length) {
      body += `<section class="section" id="sec-nested">
        <div class="section-head"><h2>嵌套类型<span class="count">${nested.length}</span></h2></div>
        <div class="type-grid">${nested.map(typeCard).join("")}</div>
      </section>`;
      toc.push({ id: "sec-nested", label: "嵌套类型" });
    }
    body += renderNotes(record.notes);
    if (record.notes && record.notes.length) toc.push({ id: "sec-notes", label: "注意" });
    body += renderSeeAlso(record.seeAlso);
    if (record.seeAlso && record.seeAlso.length)
      toc.push({ id: "sec-related", label: "相关类型" });
    body += `<section class="section" id="sec-source">
      <div class="section-head"><h2>源码</h2></div>
      <p class="small">本页数据来自 <a href="${esc(record.sourceUrl)}" target="_blank" rel="noopener"><code>${esc(record.header)}:${record.line}</code></a>。
      类型摘要与示例由 wiki 维护者整理，不改变头文件契约。</p>
    </section>`;
    toc.push({ id: "sec-source", label: "源码" });
    body += pageFooter(`${record.kindLabel} · ${record.members.length} 个成员`);
    return { title: `${record.name} · RHI 参考`, html: body, toc };
  }

  function renderGroupPage(groupId) {
    const group = GROUP_BY_ID[groupId];
    if (!group) return null;
    const types = group.types.map((key) => TYPES[key]).filter(Boolean);
    const aliases = group.aliases.map((key) => TYPES[key]).filter(Boolean);
    const functions = group.functions.map((id) => FUNCTIONS[id]).filter(Boolean);
    const constants = group.constants.map((id) => CONSTANTS[id]).filter(Boolean);
    const headers = Array.from(
      new Set(
        [...types, ...aliases, ...functions, ...constants]
          .map((record) => record.header)
          .filter(Boolean)
      )
    );
    const toc = [];
    let body = `${breadcrumb([
      { label: "概览", href: "#/" },
      { label: group.title },
    ])}
      <header class="page-head">
        <div class="title-row"><h1>${esc(group.title)}</h1><span class="kind-pill kind-struct">模块</span></div>
        <p class="page-kicker">${inline(group.description)}</p>
        <div class="meta-row">
          <span class="chip">${types.length + aliases.length} 个类型</span>
          <span class="chip">${functions.length} 个函数</span>
          <span class="chip">${constants.length} 个常量</span>
          <span class="chip">${esc(group.english)}</span>
        </div>
      </header>`;

    if (types.length) {
      body += `<section class="section" id="sec-types">
        <div class="section-head"><h2>类型<span class="count">${types.length}</span></h2></div>
        <div class="type-grid">${types.map(typeCard).join("")}</div>
      </section>`;
      toc.push({ id: "sec-types", label: "类型" });
    }
    if (aliases.length) {
      body += `<section class="section" id="sec-aliases">
        <div class="section-head"><h2>别名<span class="count">${aliases.length}</span></h2></div>
        <div class="alias-grid">${aliases
          .map(
            (record) => `<a class="alias-chip" href="${typeHref(record.key)}">
              <code>${esc(record.name)}</code><span>${esc(record.underlying)}</span>
            </a>`
          )
          .join("")}</div>
      </section>`;
      toc.push({ id: "sec-aliases", label: "别名" });
    }
    if (functions.length || constants.length) {
      body += `<section class="section" id="sec-functions">
        <div class="section-head"><h2>模块函数与常量<span class="count">${functions.length + constants.length}</span></h2>
          <a class="small" href="${groupFunctionsHref(group.id)}">完整页面 →</a></div>
        <div class="function-list">
          ${functions.map(functionRow).join("")}
          ${constants.map(functionRow).join("")}
        </div>
      </section>`;
      toc.push({ id: "sec-functions", label: "函数与常量" });
    }
    body += `<section class="section" id="sec-headers">
      <div class="section-head"><h2>源码头文件</h2></div>
      <div class="related-list">${headers
        .map(
          (header) =>
            `<a class="related-link" href="${API.repo}/blob/main/${esc(header)}" target="_blank" rel="noopener">${esc(header)}</a>`
        )
        .join("")}</div>
    </section>`;
    toc.push({ id: "sec-headers", label: "源码头文件" });
    body += pageFooter(`${group.title} · ${types.length + aliases.length} 个类型`);
    return { title: `${group.title} · RHI 模块`, html: body, toc };
  }

  function renderGroupFunctionsPage(groupId) {
    const group = GROUP_BY_ID[groupId];
    if (!group) return null;
    const functions = group.functions.map((id) => FUNCTIONS[id]).filter(Boolean);
    const constants = group.constants.map((id) => CONSTANTS[id]).filter(Boolean);
    let body = `${breadcrumb([
      { label: "概览", href: "#/" },
      { label: group.title, href: groupHref(group.id) },
      { label: "函数与常量" },
    ])}
      <header class="page-head">
        <div class="title-row"><h1>${esc(group.title)} · 函数与常量</h1><span class="kind-pill kind-function">函数</span></div>
        <p class="page-kicker">${inline(group.description)}</p>
        <div class="meta-row">
          <span class="chip">${functions.length} 个自由函数</span>
          <span class="chip">${constants.length} 个常量</span>
          <a class="chip" href="${groupHref(group.id)}">返回模块</a>
        </div>
      </header>`;
    const toc = [];
    if (functions.length) {
      body += `<section class="section" id="sec-functions">
        <div class="section-head"><h2>自由函数<span class="count">${functions.length}</span></h2></div>
        <div class="method-list">${functions
          .map(
            (fn) => `<details class="method" id="${esc(fn.slug)}">
              <summary>
                <span class="method-sig">${highlightCpp(fn.signature)}</span>
                <span class="method-tags"><span class="mini-tag">函数</span>${
                  fn.returnType ? `<span class="mini-tag">→ ${esc(fn.returnType)}</span>` : ""
                }</span>
              </summary>
              <div class="method-body">
                ${fn.summary ? `<div class="method-doc">${inline(fn.summary)}</div>` : ""}
                ${paramTable(fn.params)}
                <div class="call-label">调用形式</div>
                ${codeBlock(fn.call, "cpp")}
                ${
                  fn.examples && fn.examples.length
                    ? fn.examples
                        .map(
                          (example) =>
                            `<div class="example" style="margin-top:16px"><div class="example-title">${inline(
                              example.title || "示例"
                            )}</div>${codeBlock(example.code, "cpp")}</div>`
                        )
                        .join("")
                    : ""
                }
                <div class="small muted" style="margin-top:10px">
                  <a href="${esc(fn.sourceUrl)}" target="_blank" rel="noopener">头文件第 ${fn.line} 行</a>
                </div>
              </div>
            </details>`
          )
          .join("")}</div>
      </section>`;
      toc.push({ id: "sec-functions", label: "自由函数" });
    }
    if (constants.length) {
      body += `<section class="section" id="sec-constants">
        <div class="section-head"><h2>常量<span class="count">${constants.length}</span></h2></div>
        <div class="method-list">${constants
          .map(
            (item) => `<div class="method" id="${esc(item.slug)}" style="padding:12px 16px">
              <div class="method-sig">${highlightCpp(item.declaration)}</div>
              <div class="method-doc" style="margin:8px 0 0">${inline(item.summary)}</div>
              <div class="small muted" style="margin-top:6px">
                <a href="${esc(item.sourceUrl)}" target="_blank" rel="noopener">头文件第 ${item.line} 行</a>
              </div>
            </div>`
          )
          .join("")}</div>
      </section>`;
      toc.push({ id: "sec-constants", label: "常量" });
    }
    body += pageFooter(`${group.title} · 函数与常量`);
    return { title: `${group.title} · 函数与常量`, html: body, toc };
  }

  function renderFunctionPage(id) {
    const fn = FUNCTIONS[id];
    if (!fn) return null;
    const group = GROUP_BY_ID[fn.group];
    let body = `${breadcrumb([
      { label: "概览", href: "#/" },
      { label: group ? group.title : "API", href: group ? groupHref(group.id) : "#/" },
      { label: "函数", href: group ? groupFunctionsHref(group.id) : "#/" },
      { label: fn.name },
    ])}
      <header class="page-head">
        <div class="title-row"><h1><code>${esc(fn.name)}</code></h1><span class="kind-pill kind-function">函数</span></div>
        <p class="page-kicker">${inline(fn.summary)}</p>
        <div class="meta-row">
          <span class="chip"><span class="dot"></span>${esc(fn.namespace || "global")}</span>
          <span class="chip"><a href="${esc(fn.sourceUrl)}" target="_blank" rel="noopener">${esc(fn.header)}:${fn.line}</a></span>
          ${group ? `<span class="chip"><a href="${groupHref(group.id)}">${esc(group.title)}</a></span>` : ""}
          ${fn.diagnostic ? `<span class="chip warn">诊断 / 非生产路径</span>` : ""}
        </div>
      </header>
      <section class="section" id="sec-declaration">
        <div class="section-head"><h2>声明</h2></div>
        ${codeBlock(fn.declaration, "cpp")}
      </section>
      <section class="section" id="sec-params">
        <div class="section-head"><h2>参数与返回</h2></div>
        ${
          fn.params && fn.params.length
            ? paramTable(fn.params)
            : `<div class="empty-state">无参数。</div>`
        }
        ${fn.returnType ? `<p class="small muted" style="margin-top:12px">返回类型：<code class="inline-code">${esc(fn.returnType)}</code></p>` : ""}
      </section>
      <section class="section" id="sec-call">
        <div class="section-head"><h2>调用方法</h2></div>
        <div class="call-label">调用形式</div>
        ${codeBlock(fn.call, "cpp")}
        ${
          fn.examples && fn.examples.length
            ? fn.examples
                .map(
                  (example) =>
                    `<div class="example" style="margin-top:16px"><div class="example-title">${inline(
                      example.title || "示例"
                    )}</div>${codeBlock(example.code, "cpp")}</div>`
                )
                .join("")
            : ""
        }
      </section>`;
    if (fn.notes && fn.notes.length) body += renderNotes(fn.notes);
    body += renderSeeAlso(fn.seeAlso);
    body += pageFooter(`函数 · ${fn.headerName}`);
    const toc = [
      { id: "sec-declaration", label: "声明" },
      { id: "sec-params", label: "参数与返回" },
      { id: "sec-call", label: "调用方法" },
    ];
    return { title: `${fn.name} · RHI 函数`, html: body, toc };
  }

  function renderConstantPage(id) {
    const item = CONSTANTS[id];
    if (!item) return null;
    const group = GROUP_BY_ID[item.group];
    let body = `${breadcrumb([
      { label: "概览", href: "#/" },
      { label: group ? group.title : "API", href: group ? groupHref(group.id) : "#/" },
      { label: item.name },
    ])}
      <header class="page-head">
        <div class="title-row"><h1><code>${esc(item.name)}</code></h1><span class="kind-pill kind-constant">常量</span></div>
        <p class="page-kicker">${inline(item.summary)}</p>
        <div class="meta-row">
          <span class="chip"><a href="${esc(item.sourceUrl)}" target="_blank" rel="noopener">${esc(item.header)}:${item.line}</a></span>
          ${group ? `<span class="chip"><a href="${groupHref(group.id)}">${esc(group.title)}</a></span>` : ""}
        </div>
      </header>
      <section class="section" id="sec-declaration">
        <div class="section-head"><h2>声明</h2></div>
        ${codeBlock(item.declaration, "cpp")}
      </section>`;
    body += pageFooter("常量");
    return {
      title: `${item.name} · RHI 常量`,
      html: body,
      toc: [{ id: "sec-declaration", label: "声明" }],
    };
  }

  function renderOverview() {
    const overview = API.overview || {};
    const stats = API.stats;
    const featured = ["rhi::Device", "rhi::RenderFrame", "rhi::SceneRenderer", "rhi::ScenePreviewController"]
      .map((key) => TYPES[key])
      .filter(Boolean);
    const quickstart =
      overview.quickstart ||
      `// 最小离屏流程（示意）
using namespace mikudancestudio::rhi;

auto native = CreateOffscreenBackendDevice(1280, 720, {});
if (!native) return 1;

SceneRenderer renderer(*native.device);
PreparedModelFrame prepared;
if (!renderer.Prepare(1, frame, prepared)) return 1;

CompletionToken token;
if (!renderer.Submit(prepared, token)) return 1;
renderer.Collect();`;

    let body = `<section class="hero">
      <div class="eyebrow">RHI Developer Reference</div>
      <h1>渲染硬件接口，<br />一次读清所有类型。</h1>
      <p class="lede">${inline(
        overview.intro ||
          "MikuDanceStudio NG 的公开 RHI 契约：设备、帧图、材质、着色器、场景和平台后端。左侧按模块浏览，或在右上角搜索类型、成员和函数。"
      )}</p>
      <div class="hero-actions">
        <a class="button primary" href="${typeHref("rhi::Device")}">从 Device 开始 →</a>
        <a class="button" href="#/group/frame">查看帧图模型</a>
        <a class="button" href="#/functions">全部函数</a>
      </div>
      <div class="stat-grid">
        <div class="stat"><div class="num">${stats.types}</div><div class="label">公开类型</div></div>
        <div class="stat"><div class="num">${stats.members}</div><div class="label">成员与函数</div></div>
        <div class="stat"><div class="num">${stats.functions}</div><div class="label">自由函数</div></div>
        <div class="stat"><div class="num">${stats.enumValues}</div><div class="label">枚举值</div></div>
        <div class="stat"><div class="num">${stats.headers}</div><div class="label">头文件</div></div>
      </div>
    </section>`;

    if (featured.length) {
      body += `<section class="section" id="sec-featured">
        <div class="section-head"><h2>先读这四个</h2><span class="muted small">其余类型从左侧模块进入</span></div>
        <div class="type-grid">${featured.map(typeCard).join("")}</div>
      </section>`;
    }

    body += `<section class="section" id="sec-quickstart">
      <div class="section-head"><h2>快速开始</h2><span class="muted small">离屏渲染的最小主路径</span></div>
      ${codeBlock(quickstart, "cpp")}
    </section>`;

    if (overview.principles && overview.principles.length) {
      body += `<section class="section" id="sec-principles">
        <div class="section-head"><h2>设计原则</h2></div>
        <div class="principle-grid">${overview.principles
          .map(
            (text, index) => `<div class="principle-card">
              <div class="p-num">0${index + 1}</div>
              <p>${inline(text)}</p>
            </div>`
          )
          .join("")}</div>
      </section>`;
    }

    if (overview.layers && overview.layers.length) {
      body += `<section class="section" id="sec-layers">
        <div class="section-head"><h2>分层</h2><span class="muted small">从宿主到后端</span></div>
        <div class="layer-diagram">${overview.layers
          .map(
            (layer, index) => `${index ? '<div class="layer-arrow">↓</div>' : ""}
              <div class="layer${index === 2 ? " accent" : ""}">
                <div class="l-name">${esc(layer.name)}</div>
                <div class="l-detail">${inline(layer.detail)}</div>
                <div class="l-owns">${inline(layer.owns)}</div>
              </div>`
          )
          .join("")}</div>
      </section>`;
    }

    if (overview.readingOrder && overview.readingOrder.length) {
      body += `<section class="section" id="sec-reading">
        <div class="section-head"><h2>阅读顺序</h2></div>
        <div class="reading-grid">${overview.readingOrder
          .map(
            (text, index) => `<div class="reading-card">
              <span class="step">${index + 1}</span>
              <h3>第 ${index + 1} 步</h3>
              <p>${inline(text)}</p>
            </div>`
          )
          .join("")}</div>
      </section>`;
    }

    body += `<section class="section" id="sec-modules">
      <div class="section-head"><h2>模块</h2><span class="muted small">${GROUPS.length} 个模块</span></div>
      <div class="module-grid">${GROUPS.map(
        (group) => `<a class="module-card" href="${groupHref(group.id)}">
          <div class="mc-head"><span class="mc-title">${esc(group.title)}</span><span class="mc-count">${group.types.length + group.aliases.length}</span></div>
          <div class="mc-en">${esc(group.english)}</div>
          <div class="mc-desc">${inline(group.description)}</div>
          <div class="mc-foot">${group.functions.length + group.constants.length} 个函数 / 常量</div>
        </a>`
      ).join("")}</div>
    </section>`;

    if (overview.conventions && overview.conventions.length) {
      body += `<section class="section" id="sec-conventions">
        <div class="section-head"><h2>文档约定</h2></div>
        <ul class="note-list">${overview.conventions
          .map((note) => `<li>${inline(note)}</li>`)
          .join("")}</ul>
      </section>`;
    }

    body += `<section class="section" id="sec-maintenance">
      <div class="section-head"><h2>维护</h2></div>
      <div class="maintenance-card">
        <p>本参考由头文件自动生成，并由维护者补充中文摘要与调用示例。<strong>以后所有渲染相关的新增类型都需要陆续完善本 wiki</strong>：</p>
        <ol>
          <li>在对应的 <code class="inline-code">include/mikudancestudio/rhi*.hpp</code> 中添加类型。</li>
          <li>在 <code class="inline-code">docs/wiki/tools/annotations.json</code> 中补充摘要（推荐）和调用示例。</li>
          <li>运行 <code class="inline-code">python3 docs/wiki/tools/gen_rhi_docs.py</code>，提交生成的 <code class="inline-code">docs/wiki/data</code> 与 <code class="inline-code">docs/wiki/reference</code>。</li>
          <li>用 <code class="inline-code">python3 docs/wiki/tools/gen_rhi_docs.py --check</code> 验证没有遗漏。</li>
        </ol>
        <p class="small muted">详细说明见 <a href="${API.repo}/blob/main/docs/wiki/README.md" target="_blank" rel="noopener">docs/wiki/README.md</a>。</p>
      </div>
    </section>`;
    body += pageFooter("概览");

    return {
      title: "RHI 开发者参考 · MikuDanceStudio NG",
      html: body,
      toc: [
        { id: "sec-featured", label: "先读这四个" },
        { id: "sec-quickstart", label: "快速开始" },
        { id: "sec-principles", label: "设计原则" },
        { id: "sec-layers", label: "分层" },
        { id: "sec-reading", label: "阅读顺序" },
        { id: "sec-modules", label: "模块" },
        { id: "sec-conventions", label: "文档约定" },
        { id: "sec-maintenance", label: "维护" },
      ],
    };
  }

  function renderAllFunctions() {
    let body = `${breadcrumb([{ label: "概览", href: "#/" }, { label: "全部函数" }])}
      <header class="page-head">
        <div class="title-row"><h1>全部函数与常量</h1><span class="kind-pill kind-function">索引</span></div>
        <p class="page-kicker">按模块列出 ${API.functions.length} 个自由函数和 ${API.constants.length} 个常量。类型成员请在对应类型页查看。</p>
      </header>`;
    const toc = [];
    for (const group of GROUPS) {
      const functions = group.functions.map((id) => FUNCTIONS[id]).filter(Boolean);
      const constants = group.constants.map((id) => CONSTANTS[id]).filter(Boolean);
      if (!functions.length && !constants.length) continue;
      body += `<section class="section" id="sec-${esc(group.id)}">
        <div class="section-head"><h2>${esc(group.title)}<span class="count">${functions.length + constants.length}</span></h2>
          <a class="small" href="${groupFunctionsHref(group.id)}">完整页面 →</a></div>
        <div class="function-list">
          ${functions.map(functionRow).join("")}
          ${constants.map(functionRow).join("")}
        </div>
      </section>`;
      toc.push({ id: `sec-${group.id}`, label: group.title });
    }
    body += pageFooter("全部函数与常量");
    return { title: "全部函数 · RHI 参考", html: body, toc };
  }

  function renderNotFound() {
    return {
      title: "未找到 · RHI 参考",
      html: `${breadcrumb([{ label: "概览", href: "#/" }, { label: "未找到" }])}
        <header class="page-head"><div class="title-row"><h1>未找到该条目</h1><span class="kind-pill kind-alias">404</span></div>
        <p class="page-kicker">链接可能来自旧版本，或该类型已被移除。请从左侧模块重新进入，或使用搜索。</p></header>
        <p><a class="button" href="#/">返回概览</a></p>
        ${pageFooter("404")}`,
      toc: [],
    };
  }

  /* ------------------------------------------------------------------ */
  /* Router, TOC, boot                                                  */
  /* ------------------------------------------------------------------ */

  function parseHash() {
    const raw = location.hash.replace(/^#\/?/, "");
    if (!raw) return { name: "overview" };
    const parts = raw.split("/").map((part) => decodeURIComponent(part));
    if (parts[0] === "type" && parts[1]) {
      return {
        name: "type",
        key: parts[1],
        anchor: parts[2] || "",
      };
    }
    if (parts[0] === "group" && parts[1]) {
      if (parts[2] === "functions") return { name: "group-functions", group: parts[1] };
      return { name: "group", group: parts[1] };
    }
    if (parts[0] === "fn" && parts[1]) {
      const record = FUNCTIONS[parts[1]];
      return { name: "function", id: parts[1], record };
    }
    if (parts[0] === "const" && parts[1]) {
      const record = CONSTANTS[parts[1]];
      return { name: "constant", id: parts[1], record };
    }
    if (parts[0] === "functions") return { name: "all-functions" };
    return { name: "not-found" };
  }

  let tocScrollHandler = null;

  function setupToc(items) {
    const toc = $("#toc");
    if (tocScrollHandler) {
      window.removeEventListener("scroll", tocScrollHandler);
      tocScrollHandler = null;
    }
    if (!items || !items.length) {
      toc.innerHTML = "";
      return;
    }
    toc.innerHTML = `<div class="toc-title">本页目录</div><ul>${items
      .map(
        (item) =>
          `<li><button type="button" data-toc="${esc(item.id)}">${esc(item.label)}</button></li>`
      )
      .join("")}</ul>`;
    const links = $$("[data-toc]", toc);
    toc.onclick = (event) => {
      const button = event.target.closest("[data-toc]");
      if (!button) return;
      const section = document.getElementById(button.dataset.toc);
      if (section) section.scrollIntoView({ behavior: "smooth", block: "start" });
    };
    const sections = items
      .map((item) => ({ item, element: document.getElementById(item.id) }))
      .filter((entry) => entry.element);

    function update() {
      let current = sections.length ? sections[0].item.id : "";
      const threshold = 150;
      for (const entry of sections) {
        if (entry.element.getBoundingClientRect().top <= threshold) current = entry.item.id;
      }
      links.forEach((link) =>
        link.classList.toggle("active", link.dataset.toc === current)
      );
    }
    let ticking = false;
    tocScrollHandler = () => {
      if (ticking) return;
      ticking = true;
      requestAnimationFrame(() => {
        ticking = false;
        update();
      });
    };
    window.addEventListener("scroll", tocScrollHandler, { passive: true });
    update();
  }

  function closeMobileNav() {
    document.body.classList.remove("nav-open");
    const button = $("#menu-button");
    if (button) button.setAttribute("aria-expanded", "false");
  }

  function handleRoute() {
    closeSearch();
    closeMobileNav();
    const route = parseHash();
    let page = null;
    if (route.name === "overview") page = renderOverview();
    else if (route.name === "type") page = renderTypePage(route.key);
    else if (route.name === "group") page = renderGroupPage(route.group);
    else if (route.name === "group-functions") page = renderGroupFunctionsPage(route.group);
    else if (route.name === "function") page = renderFunctionPage(route.id);
    else if (route.name === "constant") page = renderConstantPage(route.id);
    else if (route.name === "all-functions") page = renderAllFunctions();
    if (!page) page = renderNotFound();

    const main = $("#main-content");
    main.innerHTML = page.html;
    document.title = page.title;
    setActiveNav(route);
    setupToc(page.toc);
    window.scrollTo({ top: 0, behavior: "auto" });

    if (route.name === "type" && route.anchor) {
      requestAnimationFrame(() => {
        const target = document.getElementById(route.anchor);
        if (!target) return;
        if (target.tagName === "DETAILS") target.open = true;
        target.scrollIntoView({ block: "start", behavior: "auto" });
        target.classList.add("flash");
        setTimeout(() => target.classList.remove("flash"), 1600);
      });
    } else {
      main.focus({ preventScroll: true });
    }
  }

  function setupTheme() {
    const button = $("#theme-button");
    const icon = $("#theme-icon");
    function apply(theme) {
      document.documentElement.dataset.theme = theme;
      try {
        localStorage.setItem(THEME_KEY, theme);
      } catch (error) {
        /* ignore */
      }
      icon.innerHTML =
        theme === "dark"
          ? '<circle cx="12" cy="12" r="4.2" stroke="currentColor" stroke-width="1.7"/><path d="M12 2v2.4M12 19.6V22M4.9 4.9l1.7 1.7M17.4 17.4l1.7 1.7M2 12h2.4M19.6 12H22M4.9 19.1l1.7-1.7M17.4 6.6l1.7-1.7" stroke="currentColor" stroke-width="1.7" stroke-linecap="round"/>'
          : '<path d="M20.2 14.2A8 8 0 0 1 9.8 3.8 8.3 8.3 0 1 0 20.2 14.2Z" stroke="currentColor" stroke-width="1.7" stroke-linejoin="round"/>';
      button.setAttribute("aria-label", theme === "dark" ? "切换到浅色主题" : "切换到深色主题");
    }
    apply(document.documentElement.dataset.theme === "dark" ? "dark" : "light");
    button.addEventListener("click", () => {
      apply(document.documentElement.dataset.theme === "dark" ? "light" : "dark");
    });
  }

  function setupCopy() {
    document.addEventListener("click", async (event) => {
      const button = event.target.closest("[data-copy]");
      if (!button) return;
      const code = document.getElementById(button.dataset.copy);
      if (!code) return;
      try {
        await navigator.clipboard.writeText(code.textContent);
      } catch (error) {
        const area = document.createElement("textarea");
        area.value = code.textContent;
        area.style.position = "fixed";
        area.style.opacity = "0";
        document.body.appendChild(area);
        area.select();
        try {
          document.execCommand("copy");
        } catch (fallbackError) {
          /* ignore */
        }
        area.remove();
      }
      button.textContent = "已复制";
      button.classList.add("copied");
      setTimeout(() => {
        button.textContent = "复制";
        button.classList.remove("copied");
      }, 1400);
    });
  }

  function setupSkipLink() {
    const link = $("#skip-link");
    if (!link) return;
    link.addEventListener("click", (event) => {
      event.preventDefault();
      const main = $("#main-content");
      main.focus({ preventScroll: true });
      main.scrollIntoView({ behavior: "smooth", block: "start" });
    });
  }

  function setupMobileNav() {
    const button = $("#menu-button");
    button.addEventListener("click", () => {
      const open = document.body.classList.toggle("nav-open");
      button.setAttribute("aria-expanded", String(open));
    });
    $("#backdrop").addEventListener("click", closeMobileNav);
    document.addEventListener("keydown", (event) => {
      if (event.key === "Escape") closeMobileNav();
    });
  }

  function applyApiLinks() {
    const repo = $("#repo-link");
    if (repo) repo.href = API.repo;
    const docs = $("#docs-link");
    if (docs) docs.href = `${API.repo}/blob/${API.branch}/docs/README.md`;
  }

  function init() {
    applyApiLinks();
    renderSidebar();
    setupSearch();
    setupTheme();
    setupCopy();
    setupSkipLink();
    setupMobileNav();
    window.addEventListener("hashchange", handleRoute);
    if (!location.hash) location.replace("#/");
    handleRoute();
  }

  init();
})();
