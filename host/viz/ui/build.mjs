// npm run build: src/main.jsx -> ../static/timeline.js, self-contained, plus
// ../static/timeline-LICENSES.txt with the licence of every package whose code
// is in the bundle. Both are committed: the dashboard needs no Node to run.
import { build } from "esbuild";
import { existsSync, readFileSync, writeFileSync } from "node:fs";
import { join } from "node:path";

const here = import.meta.dirname;
const out = join(here, "../static");

const result = await build({
  absWorkingDir: here,
  entryPoints: ["src/main.jsx"],
  outfile: join(out, "timeline.js"),
  bundle: true,
  minify: true,
  format: "iife",
  platform: "browser",
  target: "es2022",
  jsx: "automatic",
  // production also drops react-lang's auto-mounted devtools
  define: { "process.env.NODE_ENV": '"production"', "process.env": '{"NODE_ENV":"production"}' },
  legalComments: "none",
  banner: { js: "/* Third-party notices: timeline-LICENSES.txt */" },
  metafile: true,
  logLevel: "info",
});

const dirs = new Set();
for (const { inputs } of Object.values(result.metafile.outputs))
  for (const [file, { bytesInOutput }] of Object.entries(inputs)) {
    const pkg = file.match(/^(.*node_modules\/(?:@[^/]+\/)?[^/]+)\//);
    if (pkg && bytesInOutput > 0) dirs.add(pkg[1]);
  }
const notices = [...dirs].sort().map((dir) => {
  const { name, version, license } = JSON.parse(readFileSync(join(here, dir, "package.json"), "utf8"));
  const file = ["LICENSE", "LICENSE.md", "LICENSE.txt", "license"].map((f) => join(here, dir, f)).find(existsSync);
  if (!file) throw new Error(`${name}: no licence file, so it can't be redistributed in the bundle`);
  return `${name} ${version} (${license})\n\n${readFileSync(file, "utf8").trim()}\n`;
});
writeFileSync(join(out, "timeline-LICENSES.txt"), `Packages bundled in timeline.js\n\n${notices.join(`\n${"-".repeat(72)}\n\n`)}`);
console.log(`notices: ${notices.length} packages`);
