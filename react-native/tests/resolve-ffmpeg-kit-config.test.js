"use strict";

const assert = require("node:assert/strict");
const { spawnSync } = require("node:child_process");
const fs = require("node:fs");
const os = require("node:os");
const path = require("node:path");
const { afterEach, beforeEach, test } = require("node:test");

const {
  BINARY_VERSION,
  CONFIG_FILE_NAME,
  DEFAULT_CONFIG,
  LOCAL_ONLY_ENVIRONMENT_VARIABLE,
  isLocalArtifactOnlyEnabled,
  resolveConfig,
} = require("../scripts/resolve-ffmpeg-kit-config.js");

const tempRoots = [];

beforeEach(t => {
  const previous = process.env[LOCAL_ONLY_ENVIRONMENT_VARIABLE];
  delete process.env[LOCAL_ONLY_ENVIRONMENT_VARIABLE];
  t.after(() => {
    if (previous === undefined) delete process.env[LOCAL_ONLY_ENVIRONMENT_VARIABLE];
    else process.env[LOCAL_ONLY_ENVIRONMENT_VARIABLE] = previous;
  });
});

test("local-only environment flags reject defaults and remote overrides", () => {
  for (const value of ["1", "true", " TRUE "]) {
    process.env[LOCAL_ONLY_ENVIRONMENT_VARIABLE] = value;
    assert.equal(isLocalArtifactOnlyEnabled(), true);
    for (const config of [undefined, {wasm: "https://example.test/runtime.zip"}]) {
      const {root} = createApp(config);
      assert.throws(() => resolveConfig({appRoot: root, platform: "wasm"}), /local.only/i);
    }
    const {root} = createApp({wasm: "./local-runtime.zip"});
    assert.equal(resolveConfig({appRoot: root, platform: "wasm"}).override.kind, "local");
  }
  for (const value of ["", "false", "0"]) {
    assert.equal(isLocalArtifactOnlyEnabled({[LOCAL_ONLY_ENVIRONMENT_VARIABLE]: value}), false);
  }
});

function createApp(config) {
  const root = fs.mkdtempSync(path.join(os.tmpdir(), "ffmpeg-kit-config-"));
  tempRoots.push(root);
  if (config !== undefined) {
    fs.writeFileSync(
      path.join(root, CONFIG_FILE_NAME),
      typeof config === "string" ? config : JSON.stringify(config)
    );
  }
  const nested = path.join(root, "native", "project");
  fs.mkdirSync(nested, { recursive: true });
  return { root, nested };
}

afterEach(() => {
  for (const root of tempRoots.splice(0)) {
    fs.rmSync(root, { recursive: true, force: true });
  }
});

test("uses the documented default configuration when no config file exists", () => {
  const { nested } = createApp();
  const result = resolveConfig({ appRoot: nested, platform: "android" });

  assert.equal(result.usedDefaultConfig, true);
  assert.equal(result.configPath, null);
  assert.equal(result.type, DEFAULT_CONFIG.type);
  assert.equal(result.gpl, DEFAULT_CONFIG.gpl);
  assert.equal(result.small, DEFAULT_CONFIG.small);
  assert.equal(result.filename, "bundle-base-shared-small-lgpl-release.aar");
  assert.equal(
    result.url,
    `https://github.com/akashskypatel/ffmpeg-kit-builders/releases/download/v${BINARY_VERSION}-android/bundle-base-shared-small-lgpl-release.aar`
  );
});

test("finds configuration by walking up from a nested native project directory", () => {
  const { root, nested } = createApp({
    type: "audio",
    gpl: true,
    small: false,
  });
  const result = resolveConfig({ appRoot: nested, platform: "android" });

  assert.equal(result.appRoot, root);
  assert.equal(result.configPath, path.join(root, CONFIG_FILE_NAME));
  assert.equal(result.usedDefaultConfig, false);
  assert.equal(result.filename, "bundle-audio-shared-gpl-release.aar");
});

test("resolves Android debug bundles using base plus the debug suffix", () => {
  const { nested } = createApp({ type: "debug", gpl: true, small: true });
  const result = resolveConfig({ appRoot: nested, platform: "android" });

  assert.equal(result.artifact, "bundle-base-shared-debug-gpl");
  assert.equal(result.filename, "bundle-base-shared-debug-gpl-release.aar");
});

test("resolves all primary platform artifact naming schemes", () => {
  const { nested } = createApp({ type: "video_hw", gpl: false, small: true });

  const ios = resolveConfig({ appRoot: nested, platform: "ios" });
  const tvos = resolveConfig({ appRoot: nested, platform: "tvos" });
  const macos = resolveConfig({ appRoot: nested, platform: "macos" });
  const windows = resolveConfig({
    appRoot: nested,
    platform: "windows",
    architecture: "x64",
  });
  const linux = resolveConfig({
    appRoot: nested,
    platform: "linux",
    architecture: "x64",
  });

  assert.equal(
    ios.filename,
    "bundle-video_hw-ios-universal-small-lgpl.xcframework.zip"
  );
  assert.equal(tvos.platform, "appletvos");
  assert.equal(
    tvos.filename,
    "bundle-video_hw-appletvos-universal-small-lgpl.xcframework.zip"
  );
  assert.equal(
    macos.filename,
    "bundle-video_hw-macos-universal-small-lgpl.xcframework.zip"
  );
  assert.equal(windows.architecture, "x86_64");
  assert.equal(
    windows.filename,
    "bundle-video_hw-windows-x86_64-shared-small-lgpl.zip"
  );
  assert.equal(linux.architecture, "x86_64");
  assert.equal(
    linux.filename,
    "bundle-video_hw-linux-x86_64-shared-small-lgpl.zip"
  );
});

test("maps only the frozen Android ABI aliases", () => {
  const aliases = [
    ["arm64", "arm64"],
    ["aarch64", "arm64"],
    ["armv7a", "armv7a"],
    ["armeabi-v7a", "armv7a"],
    ["x64", "x86_64"],
    ["x86_64", "x86_64"],
  ];
  for (const [input, expected] of aliases) {
    const { nested } = createApp();
    const result = resolveConfig({
      appRoot: nested,
      platform: "android",
      architecture: input,
    });
    assert.equal(result.architecture, expected);
    assert.equal(result.filename, "bundle-base-shared-small-lgpl-release.aar");
  }
});

test("rejects unsupported platform architectures before config or override work", () => {
  const unsupported = [
    ["windows", "arm64"],
    ["windows", "aarch64"],
    ["linux", "arm64"],
    ["linux", "aarch64"],
    ["android", "x86"],
    ["android", "ia32"],
    ["ios", "x64"],
    ["appletvos", "x64"],
  ];
  for (const [platform, architecture] of unsupported) {
    const { nested } = createApp("{");
    assert.throws(
      () =>
        resolveConfig({
          appRoot: nested,
          platform,
          architecture,
        }),
      new RegExp(`Unsupported ${platform} target architecture`)
    );
  }
});

test("accepts the frozen Apple metadata matrix without changing universal filenames", () => {
  const { nested } = createApp();
  const ios = resolveConfig({
    appRoot: nested,
    platform: "ios",
    architecture: "aarch64",
  });
  const macosArm = resolveConfig({
    appRoot: nested,
    platform: "macos",
    architecture: "arm64",
  });
  const macosX64 = resolveConfig({
    appRoot: nested,
    platform: "macos",
    architecture: "x64",
  });

  assert.equal(ios.architecture, "arm64");
  assert.equal(ios.filename, "bundle-base-ios-universal-small-lgpl.xcframework.zip");
  assert.equal(macosArm.architecture, "arm64");
  assert.equal(macosX64.architecture, "x86_64");
  assert.equal(macosArm.filename, macosX64.filename);
});

test("resolves the pinned WebAssembly bundle convention", () => {
  const { nested } = createApp({ type: "base", gpl: false, small: true });
  const result = resolveConfig({ appRoot: nested, platform: "web" });

  assert.equal(result.platform, "web");
  assert.equal(result.architecture, "wasm32");
  assert.equal(
    result.filename,
    "bundle-base-wasm-wasm32-static-small-lgpl.zip"
  );
  assert.equal(
    result.url,
    `https://github.com/akashskypatel/ffmpeg-kit-builders/releases/download/v${BINARY_VERSION}-wasm/${result.filename}`
  );
  assert.equal(result.checksum.assetName, result.filename);
});

test("rejects the pre-built Web debug bundle", () => {
  for (const platform of ["web", "wasm"]) {
    const { nested } = createApp({ type: "debug" });

    assert.throws(
      () => resolveConfig({ appRoot: nested, platform }),
      new RegExp(
        `The prebuilt Web debug bundle for FFmpegKit binary ${BINARY_VERSION.replace(/\./g, "\\.")} is not browser-compatible\\.`,
      ),
    );
  }
});

test("preserves native debug bundle resolution", () => {
  const { nested } = createApp({ type: "debug", gpl: false, small: true });
  const result = resolveConfig({ appRoot: nested, platform: "android" });

  assert.equal(result.artifact, "bundle-base-shared-debug-lgpl");
  assert.equal(result.filename, "bundle-base-shared-debug-lgpl-release.aar");
});

test("allows an explicit local Web override with debug configuration", () => {
  const { nested } = createApp({ type: "debug", web: "./vendor/runtime" });
  const result = resolveConfig({ appRoot: nested, platform: "web" });

  assert.deepEqual(result.override, {
    kind: "local",
    value: "./vendor/runtime",
    resolvedPath: path.join(
      path.dirname(path.dirname(nested)),
      "vendor",
      "runtime"
    ),
  });
});

test("allows an explicit remote Web override with debug configuration", () => {
  const remote = "https://example.com/releases/debug-runtime.zip";
  const { nested } = createApp({ type: "debug", web: remote });
  const result = resolveConfig({ appRoot: nested, platform: "web" });

  assert.deepEqual(result.override, { kind: "remote", value: remote });
  assert.equal(result.filename, "debug-runtime.zip");
  assert.equal(result.url, remote);
});

test("supports separate web and wasm local overrides", () => {
  const { nested } = createApp({ wasm: "./vendor/runtime.zip" });
  const result = resolveConfig({ appRoot: nested, platform: "web" });

  assert.deepEqual(result.override, {
    kind: "local",
    value: "./vendor/runtime.zip",
    resolvedPath: path.join(
      path.dirname(path.dirname(nested)),
      "vendor",
      "runtime.zip"
    ),
  });
  assert.equal(result.filename, "runtime.zip");
});

test("maps the legacy streaming type alias to video", () => {
  const { nested } = createApp({ type: "streaming" });
  const result = resolveConfig({ appRoot: nested, platform: "android" });

  assert.equal(result.type, "video");
  assert.equal(result.filename, "bundle-video-shared-small-lgpl-release.aar");
});

test("resolves relative local overrides from the consuming app root", () => {
  const { root, nested } = createApp({ android: "./vendor/custom.aar" });
  const result = resolveConfig({ appRoot: nested, platform: "android" });

  assert.deepEqual(result.override, {
    kind: "local",
    value: "./vendor/custom.aar",
    resolvedPath: path.join(root, "vendor", "custom.aar"),
  });
  assert.equal(result.filename, "custom.aar");
  assert.equal(result.url, null);
  assert.equal(result.cacheKey.length, 16);
});

test("preserves remote overrides and derives their filename", () => {
  const remote = "https://example.com/releases/custom-bundle.aar?token=abc";
  const { nested } = createApp({ android: remote });
  const result = resolveConfig({ appRoot: nested, platform: "android" });

  assert.deepEqual(result.override, { kind: "remote", value: remote });
  assert.equal(result.filename, "custom-bundle.aar");
  assert.equal(result.url, remote);
  assert.equal(result.cacheKey.length, 16);
});

test("accepts HTTP and HTTPS remote overrides", () => {
  for (const scheme of ["http", "https"]) {
    const remote = `${scheme}://example.com/releases/custom-bundle.aar`;
    const { nested } = createApp({ android: remote });
    const result = resolveConfig({ appRoot: nested, platform: "android" });

    assert.deepEqual(result.override, { kind: "remote", value: remote });
    assert.equal(result.url, remote);
  }
});

test("rejects unsupported remote override schemes", () => {
  const { nested } = createApp({
    android: "ftp://example.com/releases/custom-bundle.aar",
  });

  assert.throws(
    () => resolveConfig({ appRoot: nested, platform: "android" }),
    /Unsupported remote URL scheme "ftp:"; only http:\/\/ and https:\/\/ URLs are supported\./
  );
});

test("local-only validation rejects default and remote artifact resolution", () => {
  const { nested: defaultRoot } = createApp({});
  assert.throws(
    () =>
      resolveConfig({ appRoot: defaultRoot, platform: "web", localOnly: true }),
    /requires an explicit local bundle override/
  );

  const { nested: remoteRoot } = createApp({
    web: "https://example.com/runtime.zip",
  });
  assert.throws(
    () =>
      resolveConfig({ appRoot: remoteRoot, platform: "web", localOnly: true }),
    /rejects remote bundle overrides/
  );
});

test("local-only validation accepts a local artifact override", () => {
  const { nested } = createApp({ web: "./vendor/runtime.zip" });
  const result = resolveConfig({
    appRoot: nested,
    platform: "web",
    localOnly: true,
  });
  assert.equal(result.override.kind, "local");
});

test("rejects invalid configuration values", () => {
  const invalidType = createApp({ type: "unknown" });
  assert.throws(
    () => resolveConfig({ appRoot: invalidType.nested, platform: "android" }),
    /Invalid bundle type: unknown/
  );

  const valid = createApp({ type: "base" });
  assert.throws(
    () => resolveConfig({ appRoot: valid.nested, platform: "beos" }),
    /Invalid platform: beos/
  );
  assert.throws(
    () =>
      resolveConfig({
        appRoot: valid.nested,
        platform: "windows",
        architecture: "mips64",
      }),
    /Unsupported architecture: mips64/
  );
});

test("rejects malformed config JSON", () => {
  const { nested } = createApp("{not-json");

  assert.throws(
    () => resolveConfig({ appRoot: nested, platform: "android" }),
    /Failed to parse/
  );
});

test("CLI emits machine-readable resolution JSON in quiet mode", () => {
  const { nested } = createApp({ type: "full", gpl: true, small: false });
  const script = path.resolve(
    __dirname,
    "..",
    "scripts",
    "resolve-ffmpeg-kit-config.js"
  );
  const result = spawnSync(
    process.execPath,
    [script, "--app-root", nested, "--platform", "android", "--quiet", "true"],
    { encoding: "utf8" }
  );

  assert.equal(result.status, 0, result.stderr);
  assert.equal(result.stderr, "");
  const resolution = JSON.parse(result.stdout);
  assert.equal(resolution.filename, "bundle-full-shared-gpl-release.aar");
});

test("CLI fails clearly when the platform argument is missing", () => {
  const script = path.resolve(
    __dirname,
    "..",
    "scripts",
    "resolve-ffmpeg-kit-config.js"
  );
  const result = spawnSync(process.execPath, [script], { encoding: "utf8" });

  assert.equal(result.status, 1);
  assert.match(result.stderr, /--platform is required/);
});

test("Apple example builds stage binaries from the shared resolver", () => {
  const buildScript = fs.readFileSync(
    path.resolve(__dirname, "..", "build.sh"),
    "utf8"
  );

  assert.match(buildScript, /scripts\/resolve-ffmpeg-kit-config\.js/);
  assert.match(buildScript, /--app-root "\$example_dir"/);
  assert.match(buildScript, /scripts\/download-ffmpeg-kit-artifact\.js/);
  assert.doesNotMatch(
    buildScript,
    /bundle-base-(?:ios|appletvos|macos)-universal-small-lgpl/
  );
  assert.doesNotMatch(
    buildScript,
    /ffmpeg-kit-builders\/releases\/download\/v[^/]+-\$\{platform\}/
  );
});
