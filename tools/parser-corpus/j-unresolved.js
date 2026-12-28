var m = {1: "chunk-a", 2: "chunk-b"};
function u(id) { return "js/" + m[id] + ".js"; }
fetch("j-unresolved-ok.html").then(function (r) { return `/api/${r.status}/x`; });
