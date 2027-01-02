// Single source of truth for the third-party runtime assets, models and license files shipped
// with Netmusic. `build.mjs` copies them into the dev bundle `dist/Netmusic.vst3` (and test copies
// in `build/`); `package-release.mjs` stages runtime assets, models and licenses inside the
// self-contained `Netmusic.vst3` bundle (models under `Contents/Resources/`, see ADR 0013).
// `source` / `toolchainPath` are relative to .toolchain/ (gitignored, see scripts/bootstrap-toolchain.mjs);
// `repoPath` is relative to the repository root (for notices authored in-tree).
// `sourceUrl` / `sourceRevision` / `sha256` / `size` pin every downloaded file for #20 packaging and
// license-gate verification. `redistribution`: 'allowed' | 'non-commercial-research' | 'forbidden';
// `commercialUse` states whether the asset may ship in a commercial build. Commercial builds
// (node scripts/build.mjs --commercial / NETMUSIC_COMMERCIAL_BUILD=1) only copy assets whose
// redistribution is 'allowed' and remove stale copies of the others.
//
// `MODEL_FINGERPRINT` identifies the bundled model pair; it must match kModelFingerprint in
// src/plugin/net/analysis.cpp so cached sidecars can never be served across a model swap.

export const BUNDLE_DIR_NAME = 'Netmusic.vst3';
export const LICENSES_DIR_REL = 'Contents/Resources/licenses';

export const MODEL_FINGERPRINT = 'beat-this-small0+drone-v2';

export const RUNTIME_ASSETS = [
  {
    id: 'onnxruntime',
    name: 'onnxruntime.dll',
    source: 'onnxruntime/bin/onnxruntime.dll',
    sourceUrl: 'https://api.nuget.org/v3-flatcontainer/microsoft.ml.onnxruntime/1.22.0/microsoft.ml.onnxruntime.1.22.0.nupkg',
    sourceRevision: '1.22.0',
    sha256: '579b636403983254346a5c1d80bd28f1519cd1e284cd204f8d4ff41f8d711559',
    size: 12418080,
    bundleTarget: 'Contents/x86_64-win/onnxruntime.dll',
    testTarget: 'build/onnxruntime.dll',
    redistribution: 'allowed',
    commercialUse: true,
    licenseLabel: 'ONNX Runtime MIT',
    licenseFiles: ['onnxruntime-LICENSE.txt', 'onnxruntime-ThirdPartyNotices.txt'],
  },
];

export const MODEL_ASSETS = [
  {
    id: 'beat-this-small0',
    modelId: 'beat-this-small0',
    role: 'bpm',
    name: 'beat_this_small0.onnx',
    source: 'models/beat_this_small0.onnx',
    sourceUrl:
      'https://huggingface.co/nilsbc/beat-this-onnx/resolve/0d66b58ee1b3b42ec5e82334949626295f3ed82b/beat_this_small0.onnx',
    sourceRevision: '0d66b58ee1b3b42ec5e82334949626295f3ed82b',
    sha256: '53fda6e96afae7f44d898fa5f020272eda967a92839306bf7a3d0898fb8a0d9a',
    size: 10555642,
    bundleTarget: 'Contents/Resources/beat_this_small0.onnx',
    testTarget: 'build/models/beat_this_small0.onnx',
    redistribution: 'allowed',
    commercialUse: true,
    licenseLabel: 'MIT（代码与权重）',
    licenseFiles: ['beat-this-LICENSE.txt'],
  },
  {
    id: 'drone-v2',
    modelId: 'drone-v2',
    role: 'key',
    name: 'drone-v2.onnx',
    source: 'models/drone-v2.onnx',
    sourceUrl:
      'https://huggingface.co/lvndry/drone/resolve/214d1c7fdefb2510f3828047fc1da51391e00089/drone-v2.onnx',
    sourceRevision: '214d1c7fdefb2510f3828047fc1da51391e00089',
    sha256: 'd0f0f1dff52150b8c3fe1b7d70958a6fe17cdb862ba921421fecefeb4d302d0f',
    size: 462056,
    bundleTarget: 'Contents/Resources/drone-v2.onnx',
    testTarget: 'build/models/drone-v2.onnx',
    redistribution: 'allowed',
    commercialUse: true,
    licenseLabel: 'MIT（代码与权重）',
    licenseFiles: ['drone-v2-LICENSE.txt'],
  },
];

// MiSans Bold is not shipped as a loose file: its unmodified bytes are linked into Netmusic.vst3 as
// an RT_RCDATA resource (type 10, id 101) by scripts/build.mjs (see ADR 0015). The pin lives here so
// the build can verify the toolchain copy and keep the notice/license files in the manifest.
export const FONT_ASSET = {
  id: 'misans-bold',
  name: 'MiSans-Bold.ttf',
  source: 'fonts/MiSans-Bold.ttf',
  sourceUrl: 'https://hyperos.mi.com/font-download/MiSans.zip',
  sourceRevision: 'MiSans.zip',
  sha256: 'd0c1d327952ed935e86fb78a97a6c182b44f2c2b08777326786b1f8b26d1fe1e',
  size: 8009316,
  resourceType: 10,
  resourceId: 101,
  redistribution: 'allowed',
  commercialUse: true,
  licenseLabel: 'MiSans Bold（小米字体）',
  licenseFiles: ['MiSans-LICENSE.pdf', 'MiSans-NOTICE.txt'],
};

// `nonCommercialOnly: true` license/notice files are only shipped when the bundle contains
// non-commercial research weights (i.e. not in --commercial builds). No bundled asset currently
// needs that flag; it stays as the manifest hook for any future restricted model.
export const LICENSE_FILES = [
  {
    bundleName: 'onnxruntime-LICENSE.txt',
    toolchainPath: 'onnxruntime/LICENSE',
    sourceUrl: 'https://api.nuget.org/v3-flatcontainer/microsoft.ml.onnxruntime/1.22.0/microsoft.ml.onnxruntime.1.22.0.nupkg',
    sha256: 'c250d6278f0b47a6439fb7592b08b58a55eb9f535aa49a1db63211c3f982b674',
    licenseLabel: 'ONNX Runtime MIT',
    nonCommercialOnly: false,
  },
  {
    bundleName: 'onnxruntime-ThirdPartyNotices.txt',
    toolchainPath: 'onnxruntime/ThirdPartyNotices.txt',
    sourceUrl: 'https://api.nuget.org/v3-flatcontainer/microsoft.ml.onnxruntime/1.22.0/microsoft.ml.onnxruntime.1.22.0.nupkg',
    sha256: 'e00f828e0a33de591a355ae6606d2625f5758da7d2c844db7821c9dd3e3647b6',
    licenseLabel: 'ONNX Runtime ThirdPartyNotices',
    nonCommercialOnly: false,
  },
  {
    bundleName: 'vst3sdk-LICENSE.txt',
    toolchainPath: 'vst3sdk/public.sdk/LICENSE.txt',
    sourceUrl: 'https://github.com/steinbergmedia/vst3_public_sdk/archive/586dc5e6c8012c3e4b01c79389375cbe96bdb1da.tar.gz',
    sha256: 'e86d79e19e4a33ebc442d2e0d083887dfc75a2a8de9fe17eeddedb84810ad74e',
    licenseLabel: 'VST3 SDK MIT',
    nonCommercialOnly: false,
  },
  {
    bundleName: 'beat-this-LICENSE.txt',
    toolchainPath: 'licenses/beat-this-LICENSE.txt',
    sourceUrl:
      'https://huggingface.co/nilsbc/beat-this-onnx/resolve/0d66b58ee1b3b42ec5e82334949626295f3ed82b/LICENSE',
    sha256: '909ab6549794a18e9bb243aacfadda4a5f308436fc2846f350755c53c4f06ae1',
    licenseLabel: 'Beat This! MIT',
    nonCommercialOnly: false,
  },
  {
    bundleName: 'drone-v2-LICENSE.txt',
    toolchainPath: 'licenses/drone-v2-LICENSE.txt',
    sourceUrl:
      'https://raw.githubusercontent.com/lvndry/drone/2c2481ca37fae2bbded615d2cf881e3774ce95e5/LICENSE',
    sha256: '4dcf65c92e83941a7324122fbc1f50e32cdff175781c2fc3d87a307742962aa4',
    licenseLabel: 'drone-v2 MIT（代码与权重）',
    nonCommercialOnly: false,
  },
  {
    bundleName: 'MiSans-LICENSE.pdf',
    toolchainPath: 'licenses/MiSans-LICENSE.pdf',
    sourceUrl:
      'https://hyperos.mi.com/font-download/MiSans%E5%AD%97%E4%BD%93%E7%9F%A5%E8%AF%86%E4%BA%A7%E6%9D%83%E8%AE%B8%E5%8F%AF%E5%8D%8F%E8%AE%AE.pdf',
    sha256: '4a93a27cd2bd81b3b5ecfd0a853144a876fa26938a93a68443c67d74172fcb86',
    licenseLabel: 'MiSans 字体知识产权许可协议（小米官方原件）',
    nonCommercialOnly: false,
  },
  {
    bundleName: 'MiSans-NOTICE.txt',
    repoPath: 'licenses/MiSans-NOTICE.txt',
    sha256: '7f3b6f092248350c6e8974298a965ea2cfa441652669233d956b7603b2a84ad4',
    licenseLabel: 'MiSans Bold 版权与来源声明（小米字体）',
    nonCommercialOnly: false,
  },
];

// Selects the license/notice files that must ship with `activeAssets` out of `allAssets`:
// a license referenced by at least one active asset is included, a license referenced only by
// excluded assets is dropped, and a license no asset references (e.g. the VST3 SDK notice) is
// always included. `nonCommercialOnly` files are only allowed when `allowNonCommercialOnly`.
export function selectLicensesForAssets(allAssets, activeAssets, licenseFiles, { allowNonCommercialOnly = true } = {}) {
  const activeSet = new Set(activeAssets);
  return licenseFiles.filter((l) => {
    if (l.nonCommercialOnly && !allowNonCommercialOnly) return false;
    const referencedBy = allAssets.filter((a) => (a.licenseFiles || []).includes(l.bundleName));
    if (referencedBy.length === 0) return true;
    return referencedBy.some((a) => activeSet.has(a));
  });
}

// Files shipped by earlier manifests (the retired MusicalKeyCNN keynet.onnx key model, its license
// snapshots and the non-commercial S-KEY model) that must be removed from dist/ and build/ so a
// stale copy can never end up in a release package.
export const OBSOLETE_BUNDLE_FILES = [
  'Contents/Resources/skey.onnx',
  'Contents/Resources/licenses/skey-weights-NOTICE.txt',
  'Contents/Resources/keynet.onnx',
  'Contents/Resources/licenses/musical-key-cnn-LICENSE.txt',
  'Contents/Resources/licenses/musical-key-cnn-rs-LICENSE.txt',
  'Contents/Resources/licenses/musical-key-cnn-rs-LICENSE-ROSA.txt',
  'Contents/Resources/licenses/musical-key-cnn-rs-SOURCE.md',
];
export const OBSOLETE_TEST_FILES = ['build/models/skey.onnx', 'build/models/keynet.onnx'];
