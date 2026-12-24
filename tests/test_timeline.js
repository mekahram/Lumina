// Run the exact offline script, including its event handlers, without a browser dependency.
const assert = require("assert").strict;
const page = require("fs").readFileSync(process.argv[2], "utf8");
const payload = page.split('id="capture">')[1].split("</script>")[0];
const script = page.split("<script>")[1].split("</script>")[0];
function render(data) {
  const nodes = {};
  function node(tag) {
    return {
      tag, children: [], style: {}, clientWidth: 900, clientHeight: 218,
      append(...values) { this.children.push(...values); },
      appendChild(value) { this.append(value); },
      replaceChildren() { this.children = []; },
      setAttribute(k,v) { this[k] = v; },
      scrollIntoView() {},
      getBoundingClientRect() { return {left:0}; }
    };
  }
  const document = {getElementById: id => nodes[id] ||= node(id),
                    createElement: node, createElementNS: (_,tag) => node(tag)};
  document.getElementById("capture").textContent = data;
  const context = {document,window:{addEventListener(){}}};
  require("vm").runInNewContext(script,context);
  return {nodes,context};
}
const real = JSON.parse(payload);
const {nodes,context} = render(payload);
assert.equal(real.ticks.length,4096);
assert.equal(nodes.matrix.children.length,4);
assert.equal(nodes.slow.children.length,11);
assert.equal(nodes.stats.children.length,7);
for (let a=0; a<3; ++a) {
  for (let b=a+1; b<4; ++b) {
    const ticks = real.ticks.map(r => Number(BigInt(r[b])-BigInt(r[a]))).sort((x,y)=>x-y);
    const stats = context.summary(a,b);
    for (const p of [50,90,99,99.9]) {
      assert.equal(stats["p"+p],ticks[Math.ceil(ticks.length*p/100)-1]/real.ticks_per_ns);
    }
    assert.equal(stats.Mean,ticks.reduce((x,y)=>x+y,0)/ticks.length/real.ticks_per_ns);
  }
}
nodes.matrix.children[1].children[2].children[0].onclick();
assert.equal(nodes.from.value,"0");
assert.equal(nodes.to.value,"2");
nodes.from.value = "2";
nodes.from.onchange();
assert.equal(nodes.to.value,"3");
assert.equal(nodes.stages.children.length,2);
nodes.metric.value = "2";
nodes.metric.onchange();
assert.equal(nodes.matrix.children[3].children[3].children[0].title,"Checked → Published · p50");
nodes.iteration.value = "4096";
nodes.iteration.onchange();
assert(nodes.next.disabled);
nodes.prev.onclick();
assert.equal(nodes.iteration.value,4095);
nodes.plot.onclick({clientX:120});
assert(nodes.iteration.value > 0 && nodes.iteration.value < 4096);
assert(!nodes.plot.children.find(c => c.tag === "path").d.match(/NaN|Infinity/));

// A single tick above 2^53 must survive parsing, subtraction, ranking and display.
const base = (1n<<64n)-101n;
const sample = {names:["A","B","C"],ticks_per_ns:2,dropped:1,
  ticks:[[0,1,3],[0,1,4],[0,1,100]].map(r=>r.map(x=>String(base+BigInt(x))))};
const fixture = render(JSON.stringify(sample));
const ui = fixture.nodes;
assert.equal(fixture.context.summary(0,1).p50,0.5);
assert.match(ui.dropped.textContent,/1 discarded/);
assert.equal(ui.slow.children[1].children[2].textContent,"B → C");
ui.slow.children[1].children[0].children[0].onclick();
assert.equal(ui.iteration.value,3);
assert.equal(ui.raw.children[3].children[1].textContent,String(base+100n));
assert.equal(ui.stages.children[2].className,"hot");
ui.to.value = "1";
ui.to.onchange();
assert.match(ui.details.textContent,/0.5 ns/);
sample.ticks = [["0","0","0"]];
const zero = render(JSON.stringify(sample)).nodes;
assert(zero.next.disabled && zero.prev.disabled);
assert(!JSON.stringify(zero).match(/NaN|Infinity/));
