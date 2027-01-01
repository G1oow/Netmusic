// Single source of truth for the third-party runtime assets, models and license files that ship
// inside dist/Netmusic.vst3 (and the copies in build/ used by the test hosts).
//
// `source` / `toolchainPath` are relative to .toolchain/ (gitignored, see scripts/bootstrap-toolchain.mjs).
// `repoPath` is relative to the repository root.
// `redistribution`: 'allowed' | 'non-commercial-research' | 'forbidden'.
//   Commercial builds (node scripts/build.mjs --commercial / NETMUSIC_COMMERCIAL_BUILD=1) only copy
//   assets whose redistribution is 'allowed', and remove stale copies of the others.

export const BUNDLE_DIR_NAME = 'Netmusic.vst3';
export const LICENSES_DIR_REL = 'Contents/Resources/licenses';

export const RUNTIME_ASSETS = [
  {
    name: 'onnxruntime.dll',
    source: 'onnxruntime/bin/onnxruntime.dll',
    bundleTarget: 'Contents/x86_64-win/onnxruntime.dll',
    testTarget: 'build/onnxruntime.dll',
    redistribution: 'allowed',
    licenseLabel: 'MIT',
  },
];

export const MODEL_ASSETS = [
  {
    id: 'beat-this-small0',
    name: 'beat_this_small0.onnx',
    source: 'models/beat_this_small0.onnx',
    bundleTarget: 'Contents/Resources/beat_this_small0.onnx',
    testTarget: 'build/models/beat_this_small0.onnx',
    redistribution: 'allowed',
    licenseLabel: 'MIT（代码与权重）',
  },
  {
    id: 'skey',
    name: 'skey.onnx',
    source: 'models/skey.onnx',
    bundleTarget: 'Contents/Resources/skey.onnx',
    testTarget: 'build/models/skey.onnx',
    redistribution: 'non-commercial-research',
    licenseLabel: '权重仅限非商业研究（禁止商业分发）',
  },
];

// `nonCommercialOnly: true` license/notice files are only shipped when the bundle contains
// non-commercial research weights (i.e. not in --commercial builds).
export const LICENSE_FILES = [
  {
    bundleName: 'onnxruntime-LICENSE.txt',
    toolchainPath: 'onnxruntime/LICENSE',
    licenseLabel: 'ONNX Runtime MIT',
    nonCommercialOnly: false,
  },
  {
    bundleName: 'onnxruntime-ThirdPartyNotices.txt',
    toolchainPath: 'onnxruntime/ThirdPartyNotices.txt',
    licenseLabel: 'ONNX Runtime ThirdPartyNotices',
    nonCommercialOnly: false,
  },
  {
    bundleName: 'vst3sdk-LICENSE.txt',
    toolchainPath: 'vst3sdk/public.sdk/LICENSE.txt',
    licenseLabel: 'VST3 SDK MIT',
    nonCommercialOnly: false,
  },
  {
    bundleName: 'beat-this-LICENSE.txt',
    toolchainPath: 'licenses/beat-this-LICENSE.txt',
    licenseLabel: 'Beat This! MIT',
    nonCommercialOnly: false,
  },
  {
    bundleName: 'skey-weights-NOTICE.txt',
    repoPath: 'scripts/notices/skey-weights-NOTICE.txt',
    licenseLabel: 'S-KEY 权重非商业研究条款说明',
    nonCommercialOnly: true,
  },
];
