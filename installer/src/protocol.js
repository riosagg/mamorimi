export const SETUP_URL = "http://192.168.4.1/";
const BASE32 = "0123456789ABCDEFGHJKMNPQRSTVWXYZ";

export class InstallError extends Error {}

export function toHex(bytes) {
  return Array.from(bytes, (byte) => byte.toString(16).padStart(2, "0")).join("");
}

function fromHex(hex) {
  return Uint8Array.from(hex.match(/../g), (pair) => parseInt(pair, 16));
}

export function labelFromMaterial(material) {
  if (material.length !== 32) throw new InstallError("基板から受け取った設定情報の長さが不正です。");
  const network = "Mimamori-" + toHex(material.subarray(16, 22));
  const apPassword = toHex(material.subarray(0, 16));
  const bits = BigInt("0x" + toHex(material.subarray(22)));
  let code = "";
  for (let shift = 75n; shift >= 0n; shift -= 5n) {
    code += BASE32[Number((bits >> shift) & 31n)];
  }
  return { network, wifiQr: `WIFI:T:WPA;S:${network};P:${apPassword};;`,
    code: code.match(/.{4}/g).join("-") };
}

export function parseProvisionerLine(line) {
  const status = /^MIMAMORI_INSTALL 1 READY (initialize|reuse) ([0-5]) ([0-9a-f]{32})$/.exec(line);
  if (status) return { initialize: status[1] === "initialize", slot: Number(status[2]), ticket: status[3] };
  const sealed = /^MIMAMORI_INSTALL 1 SEALED ([0-9a-f]{512})$/.exec(line);
  if (sealed) return { envelope: fromHex(sealed[1]) };
  const error = /^MIMAMORI_INSTALL 1 ERROR ([a-z-]+)$/.exec(line);
  if (error) {
    if (error[1] === "ambiguous-key" || error[1] === "no-key-slot") {
      throw new InstallError("この基板の保護鍵を一つに特定できないか、準備できる空きがありません。");
    }
    throw new InstallError("基板固有の設定情報の準備に失敗しました。接続し直してください。");
  }
  return null;
}

export async function authorizeLabel(status, subtle = crypto.subtle) {
  const parameters = { name: "RSA-OAEP", modulusLength: 2048,
    publicExponent: new Uint8Array([1, 0, 1]), hash: "SHA-256" };
  const keys = await subtle.generateKey(parameters, false, ["encrypt", "decrypt"]);
  const publicKey = toHex(new Uint8Array(await subtle.exportKey("spki", keys.publicKey)));
  const operation = status.initialize ? "PROVISION" : "READ";
  return { command: `MIMAMORI_CMD ${operation} ${status.slot} ${status.ticket} ${publicKey}\n`,
    privateKey: keys.privateKey };
}

export async function openLabel(privateKey, envelope, ticket, subtle = crypto.subtle) {
  const decoded = new Uint8Array(await subtle.decrypt({ name: "RSA-OAEP" }, privateKey, envelope));
  try {
    if (decoded.length !== 48 || toHex(decoded.subarray(0, 16)) !== ticket) {
      throw new InstallError("別の基板または以前の操作に対応する設定情報を拒否しました。");
    }
    return labelFromMaterial(decoded.subarray(16));
  } finally {
    decoded.fill(0);
  }
}
