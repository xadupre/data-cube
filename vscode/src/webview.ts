/** HTML of the webview displaying a snapshot. */

function escape(value: string): string {
  return value.replaceAll("&", "&amp;").replaceAll('"', "&quot;").replaceAll("<", "&lt;");
}

/**
 * Returns the page loading the viewer. When *host* is given, the page loads it before the
 * viewer so that reductions are computed by the extension instead of the page.
 */
export function webviewHtml(
  snapshot: string,
  source: string,
  script: string,
  style: string,
  host?: string,
): string {
  const hostScript = host ? `<script src="${escape(host)}"></script>\n` : "";
  return `<!doctype html>
<html lang="en"><head><meta charset="utf-8">
<meta http-equiv="Content-Security-Policy" content="default-src 'none'; script-src ${escape(source)}; style-src ${escape(source)}">
<title>Data cube</title><link rel="stylesheet" href="${escape(style)}"></head>
<body><main id="viewer"></main><script type="application/json" id="snapshot">${snapshot.replaceAll("<", "\\u003c")}</script>
${hostScript}<script src="${escape(script)}"></script></body></html>`;
}
