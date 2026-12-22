// Exercise both the source picker and call-chain navigation without a browser dependency.
const assert = require("assert");
const page = require("fs").readFileSync(process.argv[2], "utf8");
const payload = page.split('id="payload">')[1].split("</script>")[0];
const nodes = {}, window = {devicePixelRatio: 1};
function node(tag) {
    return {
        tag, children: [], style: {}, value: "", selectedIndex: 0, clientWidth: 950, clientHeight: 440,
        append(child) { this.children.push(child); },
        replaceChildren() { this.children = []; },
        getBoundingClientRect() { return {top: 0}; },
        scrollIntoView() {}, setAttribute(k, v) { this[k] = v; },
        getContext() { return {scale() {}, fillRect() {}, fillText() {}}; }
    };
}
const document = {createElement: node, getElementById: id => nodes[id] ||= node("div")};
document.getElementById("payload").textContent = payload;
function all(n) { return [n, ...n.children.flatMap(all)]; }
function find(cls) {
    return all(nodes.body).filter(n => (n.className || "").split(" ").includes(cls));
}
function run() {
    const marked = () => find("src-mark")[0].children.at(-1).textContent;
    assert(find("src-view").length === 1);
    const search = find("src-head")[0].children.find(n => n.tag === "input");
    search.value = "no such file";
    search.oninput();
    assert.equal(find("src-mark").length, 0);
    search.value = "";
    search.oninput();
    const list = find("src-list")[0];
    assert(list.children.length >= 2);
    list.children[1].onclick();
    assert.equal(list.children[1]["aria-pressed"], true);
    assert(marked().length);
    const details = all(nodes.body).find(n => n.tag === "details");
    details.open = true;
    details.ontoggle();
    const links = all(details).filter(n => n.tag === "button" && n.textContent !== "Inspect timeline");
    assert(links.length);
    links[0].onclick();
    assert(find("src-mark").length);
    assert(all(nodes.body).some(n => (n.textContent || "").includes("Baseline p99")));
    assert(!all(nodes.body).some(n => n.tag === "a" && n.href.startsWith("javascript:")));
}
require("vm").runInNewContext(page.split("<script>")[1].split("</script>")[0],
    {document, window, console});
run();
