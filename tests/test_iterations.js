// Run the iteration panel from the generated, standalone report.
const assert = require("assert").strict;
const page = require("fs").readFileSync(process.argv[2], "utf8");
const script = page.split("<script>").pop().split("</script>")[0];
const vm = require("vm");
new vm.Script(script);
const nodes = {};
function node(tag, attrs = {}) {
  return {
    tag, ...attrs, children: [], style: {}, selectedIndex: 0,
    set innerHTML(value) { this.children = []; },
    appendChild(child) { this.children.push(child); },
    setAttribute(k, v) { this[k] = v; },
    addEventListener(k, f) { this[k] = f; },
    getBoundingClientRect() { return {left: 0, width: 100}; },
  };
}
const document = {
  getElementById(id) { return nodes[id] ??= node(id); },
  createElement: node,
};
const SERIES = [];
let tip;
const context = {document, SERIES, el:node, fmtInt:String, showTooltip: (_, text, rows) => { tip = [text, rows]; }};
const extract = (start, end) => script.slice(script.indexOf(start), script.indexOf(end, script.indexOf(start)));
vm.runInNewContext(extract("function fmtNs(", "function shortName(") +
                   extract("function setupIterations()", "function renderAllCharts()"), context);
context.setupIterations();
assert(!nodes.iterationsTab);
SERIES.push({label:"Risk", entry:{calls:300, samples_ns:Array.from({length:257}, (_, i) => i)}},
            {label:"Single", entry:{calls:1, samples_ns:[0]}});
context.setupIterations();
assert(nodes.iterationPrev.disabled && !nodes.iterationNext.disabled);
assert.match(nodes.iterationRange.textContent, /Retained 257 of 300/);
nodes.iterationNext.onclick();
assert(nodes.iterationNext.disabled && !nodes.iterationPrev.disabled);
nodes.svgIterations.children.at(-1).mousemove({clientX: 50});
assert.equal(tip[0], "Iteration 257");
assert.equal(tip[1][0][1], "256 ns");
nodes.iterationSelect.selectedIndex = 1;
nodes.iterationSelect.onchange();
assert(nodes.iterationNext.disabled && nodes.iterationPrev.disabled);
assert.match(nodes.iterationRange.textContent, /Iterations 1–1/);
assert(!JSON.stringify(nodes.svgIterations).match(/NaN|Infinity/));
