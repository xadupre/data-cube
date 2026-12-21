function webviewHtml(snapshot, source, script, style) {
    const escape = value => value.replaceAll("&", "&amp;").replaceAll('"', "&quot;").replaceAll("<", "&lt;");
    return `<!doctype html>
<html lang="en"><head><meta charset="utf-8">
<meta http-equiv="Content-Security-Policy" content="default-src 'none'; script-src ${escape(source)}; style-src ${escape(source)}">
<title>Data cube</title><link rel="stylesheet" href="${escape(style)}"></head>
<body><main id="viewer"></main><script type="application/json" id="snapshot">${snapshot.replaceAll("<", "\\u003c")}</script>
<script src="${escape(script)}"></script></body></html>`;
}

module.exports = { webviewHtml };
