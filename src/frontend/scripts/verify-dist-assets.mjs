import { readFile, stat } from "node:fs/promises";
import path from "node:path";
import { fileURLToPath } from "node:url";

const frontendRoot = path.resolve(path.dirname(fileURLToPath(import.meta.url)), "..");
const distRoot = path.join(frontendRoot, "dist");
const indexPath = path.join(distRoot, "index.html");
const indexHtml = await readFile(indexPath, "utf8");
const references = [...indexHtml.matchAll(/\b(?:src|href)=["']([^"']+)["']/gi)]
  .map((match) => match[1])
  .filter((reference) => !/^(?:[a-z][a-z0-9+.-]*:|#)/i.test(reference));

const missing = [];
for (const reference of references) {
  const pathname = decodeURIComponent(reference.split(/[?#]/, 1)[0]);
  const assetPath = path.resolve(distRoot, `.${pathname.startsWith("/") ? pathname : `/${pathname}`}`);

  if (!assetPath.startsWith(`${distRoot}${path.sep}`)) {
    missing.push(`${reference} (dist 밖 경로)`);
    continue;
  }

  try {
    if (!(await stat(assetPath)).isFile()) missing.push(reference);
  } catch {
    missing.push(reference);
  }
}

if (missing.length > 0) {
  throw new Error(`dist/index.html에서 참조하지만 없는 파일: ${missing.join(", ")}`);
}

console.log(`Verified ${references.length} local asset reference(s) in dist/index.html.`);
