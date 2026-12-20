import assert from "node:assert/strict";
import { subtle } from "node:crypto";
import { test } from "node:test";

import { authorizeLabel, labelFromMaterial, openLabel, parseProvisionerLine } from "../src/protocol.js";

const testTicket = "a1".repeat(16);
const dummyMaterial = new Uint8Array(32).fill(0);
dummyMaterial[16] = 0x12;

test("device-specific QR and code use the firmware format", () => {
  const result = labelFromMaterial(dummyMaterial);
  assert.deepEqual(result, {
    network: "Mimamori-120000000000",
    wifiQr: `WIFI:T:WPA;S:Mimamori-120000000000;P:${"0".repeat(32)};;`,
    code: "0000-0000-0000-0000",
  });
});

test("the temporary public key is sent over USB and the result is tied to this operation", async () => {
  const status = parseProvisionerLine(`MIMAMORI_INSTALL 1 READY reuse 5 ${testTicket}`);
  const { command, privateKey } = await authorizeLabel(status, subtle);
  assert.equal(privateKey.extractable, false);
  assert.match(command, /^MIMAMORI_CMD READ 5 [0-9a-f]{32} [0-9a-f]+\n$/);
  const publicKey = await subtle.importKey("spki", Buffer.from(command.trim().split(" ").at(-1), "hex"),
    { name: "RSA-OAEP", hash: "SHA-256" }, false, ["encrypt"]);
  const message = Buffer.concat([Buffer.from(testTicket, "hex"), dummyMaterial]);
  const sealed = await subtle.encrypt({ name: "RSA-OAEP" }, publicKey, message);
  const parsed = parseProvisionerLine("MIMAMORI_INSTALL 1 SEALED " + Buffer.from(sealed).toString("hex"));
  assert.deepEqual(await openLabel(privateKey, parsed.envelope, testTicket, subtle), labelFromMaterial(dummyMaterial));
  await assert.rejects(openLabel(privateKey, parsed.envelope, "ff".repeat(16), subtle));
});

test("ordinary diagnostic lines and ambiguous slots cannot authorize provisioning", () => {
  assert.equal(parseProvisionerLine("INFO: no keys found"), null);
  assert.equal(parseProvisionerLine(`MIMAMORI_INSTALL 1 READY initialize 6 ${testTicket}`), null);
  assert.throws(() => parseProvisionerLine("MIMAMORI_INSTALL 1 ERROR ambiguous-key"));
});
