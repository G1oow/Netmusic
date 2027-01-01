// Single source of truth for the third-party runtime assets, models and license files shipped
// with Netmusic. `build.mjs` copies them into the dev bundle `dist/Netmusic.vst3` (and test copies
// in `build/`); `package-release.mjs` stages runtime assets, models and licenses inside the
// self-contained `Netmusic.vst3` bundle (models under `Contents/Resources/`, see ADR 0013).
// `source` / `toolchainPath` are relative to .toolchain/ (gitignored, see scripts/bootstrap-toolchain.mjs).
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

export const MODEL_FINGERPRINT = 'beat-this-small0+musical-key-cnn-keynet';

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
    id: 'musical-key-cnn-keynet',
    modelId: 'musical-key-cnn-keynet',
    role: 'key',
    name: 'keynet.onnx',
    source: 'models/keynet.onnx',
    sourceUrl:
      'https://raw.githubusercontent.com/padenot/musical-key-cnn-rs/013a12ef729cf824a8ba553015257b8181a0685f/models/keynet.onnx',
    sourceRevision: '013a12ef729cf824a8ba553015257b8181a0685f',
    sha256: '68a2688c211486e3ec71f353bc5d6d8185a4e3450b2823326fc55233497ac3f7',
    size: 1852765,
    bundleTarget: 'Contents/Resources/keynet.onnx',
    testTarget: 'build/models/keynet.onnx',
    redistribution: 'allowed',
    commercialUse: true,
    licenseLabel: 'MIT（代码与权重）',
    licenseFiles: [
      'musical-key-cnn-LICENSE.txt',
      'musical-key-cnn-rs-LICENSE.txt',
      'musical-key-cnn-rs-LICENSE-ROSA.txt',
      'musical-key-cnn-rs-SOURCE.md',
    ],
  },
];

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
    bundleName: 'musical-key-cnn-LICENSE.txt',
    toolchainPath: 'licenses/musical-key-cnn-LICENSE.txt',
    sourceUrl: 'https://raw.githubusercontent.com/a1ex90/MusicalKeyCNN/61d8fc170f262410f66a12057adffc5aceea0b2c/LICENSE',
    sha256: 'b067c3dcb70970499fa58350e6327aa806ce3c92bfb01e77ea5df5bb951b125b',
    licenseLabel: 'MusicalKeyCNN MIT（代码与 keynet.pt 权重）',
    nonCommercialOnly: false,
  },
  {
    bundleName: 'musical-key-cnn-rs-LICENSE.txt',
    toolchainPath: 'licenses/musical-key-cnn-rs-LICENSE.txt',
    sourceUrl: 'https://raw.githubusercontent.com/padenot/musical-key-cnn-rs/013a12ef729cf824a8ba553015257b8181a0685f/LICENSE',
    sha256: 'dc3df300579b3d2eb1d1f0b999fdfe60232f592d702f6c52986edf6b46358db4',
    licenseLabel: 'musical-key-cnn-rs MIT（keynet.onnx 导出与 CQT 前端）',
    nonCommercialOnly: false,
  },
  {
    bundleName: 'musical-key-cnn-rs-LICENSE-ROSA.txt',
    toolchainPath: 'licenses/musical-key-cnn-rs-LICENSE-ROSA.txt',
    sourceUrl:
      'https://raw.githubusercontent.com/padenot/musical-key-cnn-rs/013a12ef729cf824a8ba553015257b8181a0685f/LICENSE-ROSA',
    sha256: '4657b3953fe27e2322e1c2188c9a7a33111d6c435a8cae28af8f5704de4f1bf1',
    licenseLabel: 'rosa CQT 算法 MIT',
    nonCommercialOnly: false,
  },
  {
    bundleName: 'musical-key-cnn-rs-SOURCE.md',
    toolchainPath: 'licenses/musical-key-cnn-rs-SOURCE.md',
    sourceUrl:
      'https://raw.githubusercontent.com/padenot/musical-key-cnn-rs/013a12ef729cf824a8ba553015257b8181a0685f/models/SOURCE.md',
    sha256: '8472f3cc9e898afec73e10c7c18eda37d388b1879e4e85274337e9d20d46c9b8',
    licenseLabel: 'MusicalKeyCNN 模型来源说明',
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

// Files shipped by earlier manifests (the non-commercial S-KEY key model) that must be removed
// from dist/ and build/ so a stale copy can never end up in a release package.
export const OBSOLETE_BUNDLE_FILES = [
  'Contents/Resources/skey.onnx',
  'Contents/Resources/licenses/skey-weights-NOTICE.txt',
];
export const OBSOLETE_TEST_FILES = ['build/models/skey.onnx'];
