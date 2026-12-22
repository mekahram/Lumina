// Included inline only in reports containing source excerpts.
function sourceView(host, groups, formatNs, initial) {
  const rows = [];
  let total = 0;
  for (const group of groups) {
    for (const entry of group.entries) {
      if (entry.kind && entry.kind !== "function") continue;
      total++;
      const code = group.sources?.[entry.source_ref];
      if (!Array.isArray(code?.lines)) continue;
      rows.push({entry, code, samples: group.line_samples, label: entry.thread || group.label,
                 p99: entry.p99_ns ?? entry.percentiles_ns?.["99"]});
    }
  }
  if (!rows.length) return null;
  function add(parent, tag, text, cls) {
    const node = document.createElement(tag);
    if (text !== undefined) node.textContent = text;
    if (cls) node.className = cls;
    parent.append(node);
    return node;
  }
  const root = add(host, "div", undefined, "src-view");
  root.id = "source";
  add(root, "style", `
    .src-view{margin:22px 0;padding:20px 0;border-top:1px solid #31425d;color:#dbe6f8;scroll-margin:12px}
    .src-view h2{margin:0;font-size:19px}.src-view p{margin:5px 0;color:#acbed8;font-size:13px}
    .src-head{display:flex;align-items:center;justify-content:space-between;gap:10px;flex-wrap:wrap}
    .src-view select,.src-view input{font:inherit;font-size:13px;color:inherit;background:#15253b;border:1px solid #364969;padding:7px 10px;border-radius:5px}
    .src-columns{display:grid;grid-template-columns:minmax(300px,2fr) minmax(0,4fr);gap:18px;margin:15px 0}
    .src-list{max-height:460px;overflow:auto}.src-list button{display:block;cursor:pointer;text-align:left;border:0;border-bottom:1px solid #293a53;width:100%;color:inherit;background:#121e30;padding:11px 13px;border-radius:0}
    .src-list button:hover{background:#1c3051}.src-list button[aria-pressed=true]{background:#1b3c69;box-shadow:inset 3px 0 #5599ff}
    .src-view button:focus-visible,.src-view a:focus-visible{outline:2px solid #8bc2ff;outline-offset:-2px}
    .src-name{font:13px/1.6 ui-monospace,monospace;overflow:hidden;text-overflow:ellipsis;white-space:nowrap}
    .src-meta{font:12px/1.6 system-ui;color:#bacce6;font-variant-numeric:tabular-nums}
    .src-detail{min-width:0;overflow-wrap:anywhere}.src-detail a{color:#9ac7ff;text-decoration:underline}
    .src-code{margin-top:12px;background:#0b1424;border:1px solid #2c405e;border-radius:5px;overflow:auto;max-height:420px;padding:8px 0}
    .src-line{white-space:pre;min-width:100%;width:max-content;font:13px/1.65 ui-monospace,monospace;padding-right:12px;border-left:3px solid transparent}
    .src-line code{background:none;color:inherit;font:inherit;padding:0}
    .src-mark{background:#183d70;border-left-color:#63a7ff}.src-num,.src-hits{display:inline-block;min-width:4em;margin-right:15px;text-align:right;color:#88a2c5}
    .src-hits{color:#ffc4c9}.src-up{color:#ff9aa7}.src-down{color:#8fc8ff}
    @media(max-width:850px){.src-columns{grid-template-columns:minmax(0,1fr)}.src-list{max-height:220px}}
  `);
  const head = add(root, "div", undefined, "src-head");
  add(head, "h2", "Source correlation");
  const query = add(head, "input");
  query.type = "search";
  query.placeholder = "Find a function or file";
  query.setAttribute("aria-label", query.placeholder);
  const sort = add(head, "select");
  sort.setAttribute("aria-label", "Rank by");
  for (const label of ["Total time", "p99", "Maximum", "Calls"]) add(sort, "option", label);
  add(root, "p", rows.length + " of " + total + " function entries mapped · Times cover entire calls. Blue marks the debug location.");
  const columns = add(root, "div", undefined, "src-columns");
  const list = add(columns, "div", undefined, "src-list");
  const detail = add(columns, "div", undefined, "src-detail");
  let selected = initial;
  function inspect(row) {
    const {entry, label, code, p99, samples} = row;
    selected = entry;
    for (const button of list.children) button.setAttribute("aria-pressed", button.entry === entry);
    detail.replaceChildren();
    add(detail, "div", entry.name, "src-name").title = entry.name;
    add(detail, "p", label + " · " + entry.calls.toLocaleString("en-US") + " calls · p99 " +
        formatNs(p99) + " · max " + formatNs(entry.max_ns) + " · total " + formatNs(entry.total_ns));
    if (entry.baseline_p99_ns != null) {
      const delta = p99 - entry.baseline_p99_ns;
      const diff = add(detail, "div", "Baseline p99 " + formatNs(entry.baseline_p99_ns) +
        " → " + formatNs(p99) + "   (" + (delta < 0 ? "−" : "+") + formatNs(Math.abs(delta)) + ")");
      diff.className = delta > 0 ? "src-up" : "src-down";
    }
    const url = /^https:\/\/github\.com\/[\w.-]+\/[\w.-]+\/blob\/[a-f0-9]{40,64}\//.test(code.url) ? code.url : null;
    const loc = add(detail, "div", undefined, "src-meta");
    add(loc, "span", code.path + ":" + code.line + (entry.link_address ? " · " + entry.link_address : ""));
    if (url) {
      const link = add(loc, "a", "   Open on GitHub");
      link.href = url + "#L" + code.line;
      link.target = "_blank";
      link.rel = "noreferrer";
    }
    const hits = samples?.files?.[code.path] || {};
    if (samples) add(detail, "p", "Red shows sampled leaf PCs across threads · " +
        samples.mapped + " of " + samples.samples + " mapped in this capture.");
    const peak = code.lines.reduce((m, _, i) => Math.max(m, hits[code.start+i] || 0), 1);
    const source = add(detail, "div", undefined, "src-code");
    let marker;
    for (let i = 0; i < code.lines.length; ++i) {
      const n = code.start + i;
      const line = add(source, "div", undefined, n === code.line ? "src-line src-mark" : "src-line");
      if (n === code.line) marker = line;
      const num = add(line, url ? "a" : "span", n, "src-num");
      if (url) {
        num.href = url + "#L" + n;
        num.target = "_blank";
        num.rel = "noreferrer";
      }
      if (samples) add(line, "span", hits[n] || "·", "src-hits");
      if (hits[n]) line.style.backgroundColor = "rgba(210,51,77," + (.13+.44*hits[n]/peak) + ")";
      add(line, "code", code.lines[i]);
    }
    if (marker) source.scrollTop = marker.getBoundingClientRect().top -
      source.getBoundingClientRect().top - source.clientHeight / 2;
  }
  function show() {
    const text = query.value.toLowerCase();
    const visible = rows.filter(r => (r.entry.name+" "+r.code.path+" "+r.label).toLowerCase().includes(text));
    const metric = r => [r.entry.total_ns, r.p99, r.entry.max_ns, r.entry.calls][sort.selectedIndex];
    visible.sort((a,b) => metric(b)-metric(a));
    list.replaceChildren();
    for (const row of visible) {
      const b = add(list, "button");
      b.entry = row.entry;
      add(b, "div", row.entry.name, "src-name").title = row.entry.name;
      add(b, "div", row.label + " · p99 " + formatNs(row.p99) + " · total " + formatNs(row.entry.total_ns), "src-meta");
      b.onclick = () => inspect(row);
      row.button = b;
    }
    const chosen = visible.find(r => r.entry === selected) || visible[0];
    if (chosen) {
      inspect(chosen);
      list.scrollTop = chosen.button.offsetTop - visible[0].button.offsetTop;
    } else {
      detail.replaceChildren();
      add(list, "p", "No matching function or file.");
    }
  }
  query.oninput = sort.onchange = show;
  show();
  return entry => {
    selected = entry;
    query.value = "";
    show();
    root.scrollIntoView({block:"start"});
  };
}
