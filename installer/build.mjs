import { createHash } from "node:crypto";
import { copyFile, cp, mkdir, readFile, writeFile } from "node:fs/promises";
import { join, resolve } from "node:path";
import { fileURLToPath } from "node:url";

import { build } from "esbuild";

import { planInstallation, SECTOR_SIZE } from "./src/flash-layout.js";
import { ramImage, TARGETS } from "./src/firmware.js";

const root = fileURLToPath(new URL(".", import.meta.url));
const out = process.env.MAMORIMI_INSTALLER_OUT || join(root, "dist");
const [c3App, c3Ram, s3App, s3Ram, ...extra] = process.argv.slice(2);
if (!s3Ram || extra.length) {
  throw new Error("Usage: npm run build -- C3_APP_BUILD C3_RAM_BUILD S3_APP_BUILD S3_RAM_BUILD");
}

async function stage(model, app, ram) {
  const { name, id } = TARGETS[model];
  const inputs = {
    "bootloader.bin": resolve(app, "bootloader/bootloader.bin"),
    "partition-table.bin": resolve(app, "partition_table/partition-table.bin"),
    "application.bin": resolve(app, "mamorimi_g0.bin"),
    "provisioner.bin": resolve(ram, "mimamori_provisioner.bin"),
  };
  const data = Object.fromEntries(await Promise.all(Object.entries(inputs).map(async ([name, path]) =>
    [name, new Uint8Array(await readFile(path))])));
  for (const file of ["bootloader.bin", "application.bin"]) {
    const bytes = data[file];
    if (bytes.length < 24 || bytes[0] !== 0xe9 || new DataView(bytes.buffer).getUint16(12, true) !== id) {
      throw new Error(`Unexpected image for ${model}: ${file}`);
    }
  }
  ramImage(data["provisioner.bin"], id);
  planInstallation(new Uint8Array(SECTOR_SIZE).fill(0xff), {
    bootloader: data["bootloader.bin"], table: data["partition-table.bin"],
    application: data["application.bin"],
  });
  const destination = join(out, "firmware", name);
  await mkdir(destination, { recursive: true });
  const files = {};
  for (const [file, bytes] of Object.entries(data)) {
    await writeFile(join(destination, file), bytes);
    files[file] = createHash("sha256").update(bytes).digest("hex");
  }
  await writeFile(join(destination, "manifest.json"), JSON.stringify({ protocol: 1, chip: id, files }, null, 2) + "\n");
}

await Promise.all([
  stage("ESP32-C3", c3App, c3Ram),
  stage("ESP32-S3", s3App, s3Ram),
]);

await build({
  absWorkingDir: root,
  entryPoints: ["src/install.js"],
  outfile: join(out, "install.js"),
  platform: "browser",
  format: "esm",
  target: ["chrome89", "edge89"],
  bundle: true,
  legalComments: "linked",
  banner: { js: "/*! Includes QR Code Generator, Copyright (c) 2009 Kazuhiko Arase (MIT). See licenses/. */" },
});

const licenses = {
  "esptool-js": "LICENSE",
  "js-md5": "LICENSE.txt",
  "pako": "LICENSE",
  "atob-lite": "LICENSE.md",
};
const repo = resolve(root, "..");
await cp(join(repo, "licenses"), join(out, "licenses"), { recursive: true });
await Promise.all([
  ...["LICENSE", "THIRD_PARTY_NOTICES", "SBOM.cdx.json"].map(name =>
    copyFile(join(repo, name), join(out, name))),
  copyFile(join(root, "package-lock.json"), join(out, "installer-dependencies.json")),
  copyFile(join(root, "node_modules/pako/lib/zlib/README"), join(out, "licenses/pako-zlib.txt")),
  copyFile(join(root, "index.html"), join(out, "index.html")),
  copyFile(join(root, "style.css"), join(out, "style.css")),
  copyFile(join(root, "qrcode-license.txt"), join(out, "licenses", "qrcode-generator.txt")),
  ...["APACHE", "MIT"].map(kind =>
    copyFile(join(root, "node_modules/esp-flasher-stub", `LICENSE-${kind}`),
      join(out, "licenses", `esp-flasher-stub-${kind}.txt`))),
  ...Object.entries(licenses).map(([pkg, license]) =>
    copyFile(join(root, "node_modules", pkg, license), join(out, "licenses", `${pkg}.txt`))),
]);
console.log(`Installer available in ${out}`);
