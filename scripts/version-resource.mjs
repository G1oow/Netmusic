// Builds a COFF object carrying a Windows RT_VERSION resource (VS_VERSIONINFO) for Netmusic.vst3.
// The repo-local toolchain has no rc.exe and lld-link rejects .res files, but it merges COFF
// sections named `.rsrc$01` (resource directory) and `.rsrc$02` (data) into the output `.rsrc`
// and resolves ADDR32NB relocations for the data entry, so the resource is assembled here in
// plain Node and linked like any other object file.
import { PROJECT_NAME, VENDOR, versionNumbers } from './version.mjs';

const RT_VERSION = 16;
const RES_ID_VERSION = 1;
const LANG_US_EN = 0x0409;
const CODEPAGE_UNICODE = 0x04b0;

function align4(n) {
  return (n + 3) & ~3;
}

function utf16z(s) {
  return Buffer.from(`${s}\0`, 'utf16le');
}

// One VS_VERSIONINFO-style block: header (length/valueLength/type/key) + optional value + children.
function block({ key, value = Buffer.alloc(0), valueLength, type, children = [] }) {
  const keyBuf = utf16z(key);
  const afterKey = align4(6 + keyBuf.length);
  const afterValue = align4(afterKey + value.length);
  const childrenBuf = Buffer.concat(children);
  const total = afterValue + childrenBuf.length;
  const buf = Buffer.alloc(total);
  buf.writeUInt16LE(total, 0);
  buf.writeUInt16LE(valueLength !== undefined ? valueLength : value.length, 2);
  buf.writeUInt16LE(type, 4);
  keyBuf.copy(buf, 6);
  value.copy(buf, afterKey);
  childrenBuf.copy(buf, afterValue);
  return buf;
}

function stringEntry(key, value) {
  const valueBuf = utf16z(value);
  return block({ key, value: valueBuf, valueLength: valueBuf.length / 2, type: 1 });
}

// fileType is written into the fixed file info (offset 36): 2 = VFT_DLL (default), 1 = VFT_APP.
export function fixedFileInfo(parsed, fileType = 2) {
  const [a, b, c, d] = versionNumbers(parsed);
  const buf = Buffer.alloc(52);
  buf.writeUInt32LE(0xfeef04bd, 0); // dwSignature
  buf.writeUInt32LE(0x00010000, 4); // dwStrucVersion
  buf.writeUInt32LE(((a << 16) | b) >>> 0, 8); // dwFileVersionMS
  buf.writeUInt32LE(((c << 16) | d) >>> 0, 12); // dwFileVersionLS
  buf.writeUInt32LE(((a << 16) | b) >>> 0, 16); // dwProductVersionMS
  buf.writeUInt32LE(((c << 16) | d) >>> 0, 20); // dwProductVersionLS
  buf.writeUInt32LE(0x0000003f, 24); // dwFileFlagsMask
  buf.writeUInt32LE(0, 28); // dwFileFlags
  buf.writeUInt32LE(0x00040004, 32); // VOS_NT_WINDOWS32
  buf.writeUInt32LE(fileType, 36); // dwFileType (VFT_DLL = 2, VFT_APP = 1)
  buf.writeUInt32LE(0, 40); // dwFileSubtype
  buf.writeUInt32LE(0, 44); // dwFileDateMS
  buf.writeUInt32LE(0, 48); // dwFileDateLS
  return buf;
}

// VS_VERSIONINFO block (RT_VERSION resource payload). Every option is optional and defaults to
// the plugin identity, so the no-options output stays byte-identical.
//   options.fileDescription  default `${PROJECT_NAME} VST3 plugin`
//   options.internalName     default PROJECT_NAME
//   options.originalFilename default `${PROJECT_NAME}.vst3`
//   options.productName      default PROJECT_NAME
//   options.fileType         default 2 (VFT_DLL); 1 = VFT_APP for standalone executables
export function versionInfoBlock(parsed, vendor = VENDOR, options = {}) {
  const opts = options || {};
  const fileDescription = opts.fileDescription !== undefined ? String(opts.fileDescription) : `${PROJECT_NAME} VST3 plugin`;
  const internalName = opts.internalName !== undefined ? String(opts.internalName) : PROJECT_NAME;
  const originalFilename = opts.originalFilename !== undefined ? String(opts.originalFilename) : `${PROJECT_NAME}.vst3`;
  const productName = opts.productName !== undefined ? String(opts.productName) : PROJECT_NAME;
  const fileType = opts.fileType !== undefined ? opts.fileType : 2;
  const strings = [
    ['CompanyName', vendor],
    ['FileDescription', fileDescription],
    ['FileVersion', parsed.version],
    ['InternalName', internalName],
    ['LegalCopyright', `Copyright (C) ${vendor}`],
    ['OriginalFilename', originalFilename],
    ['ProductName', productName],
    ['ProductVersion', parsed.version],
  ];
  const stringTable = block({
    key: '040904b0',
    type: 1,
    children: strings.map(([k, v]) => stringEntry(k, v)),
  });
  const stringFileInfo = block({ key: 'StringFileInfo', type: 1, children: [stringTable] });
  const translation = Buffer.alloc(4);
  translation.writeUInt16LE(LANG_US_EN, 0);
  translation.writeUInt16LE(CODEPAGE_UNICODE, 2);
  const varEntry = block({ key: 'Translation', value: translation, type: 0 });
  const varFileInfo = block({ key: 'VarFileInfo', type: 1, children: [varEntry] });
  return block({
    key: 'VS_VERSION_INFO',
    value: fixedFileInfo(parsed, fileType),
    type: 0,
    children: [stringFileInfo, varFileInfo],
  });
}

// Resource directory (.rsrc$01): root -> type 16 -> name 1 -> language 1033 -> data entry.
// The data entry's OffsetToData field is filled by an ADDR32NB relocation to |.rsrc$02|.
export function resourceDirectory(dataLength) {
  const dirRoot = 0;
  const dirType = 24;
  const dirName = 48;
  const dataEntryOff = 72;
  const buf = Buffer.alloc(88);
  const writeDir = (off, id, childOff, isSubdir) => {
    buf.writeUInt32LE(0, off);
    buf.writeUInt32LE(0, off + 4);
    buf.writeUInt16LE(0, off + 8);
    buf.writeUInt16LE(0, off + 10);
    buf.writeUInt16LE(0, off + 12);
    buf.writeUInt16LE(1, off + 14);
    buf.writeUInt32LE(id >>> 0, off + 16);
    buf.writeUInt32LE(isSubdir ? (0x80000000 | childOff) >>> 0 : childOff, off + 20);
  };
  writeDir(dirRoot, RT_VERSION, dirType, true);
  writeDir(dirType, RES_ID_VERSION, dirName, true);
  writeDir(dirName, LANG_US_EN, dataEntryOff, false);
  buf.writeUInt32LE(0, dataEntryOff); // OffsetToData (ADDR32NB relocation)
  buf.writeUInt32LE(dataLength, dataEntryOff + 4);
  buf.writeUInt32LE(0, dataEntryOff + 8); // CodePage (binary resource)
  buf.writeUInt32LE(0, dataEntryOff + 12);
  return { buf, dataEntryOff };
}

// Minimal COFF object with .rsrc$01 (directory + one relocation) and .rsrc$02 (version data).
export function buildVersionObject(parsed, vendor = VENDOR, options = {}) {
  const data = versionInfoBlock(parsed, vendor, options);
  const { buf: rsrc, dataEntryOff } = resourceDirectory(data.length);
  const rsrcRaw = Buffer.alloc(align4(rsrc.length));
  rsrc.copy(rsrcRaw);
  const dataRaw = Buffer.alloc(align4(data.length));
  data.copy(dataRaw);

  const numSections = 2;
  const rawPtrRsrc = 20 + 40 * numSections;
  const rawPtrData = rawPtrRsrc + rsrcRaw.length;
  const relocPtr = rawPtrData + dataRaw.length;
  const reloc = Buffer.alloc(10);
  reloc.writeUInt32LE(dataEntryOff, 0);
  reloc.writeUInt32LE(0, 4); // symbol 0 = .rsrc$02
  reloc.writeUInt16LE(3, 8); // IMAGE_REL_AMD64_ADDR32NB
  const strName = '.rsrc$02\0';
  const strTable = Buffer.alloc(4 + strName.length);
  strTable.writeUInt32LE(strTable.length, 0);
  strTable.write(strName, 4, 'ascii');
  const symTablePtr = relocPtr + reloc.length;
  const symTable = Buffer.alloc(18);
  symTable.writeUInt32LE(0, 0);
  symTable.writeUInt32LE(4, 4); // string table offset of ".rsrc$02"
  symTable.writeUInt32LE(0, 8);
  symTable.writeInt16LE(2, 12); // section number of .rsrc$02
  symTable.writeUInt16LE(0, 14);
  symTable.writeUInt8(2, 16); // IMAGE_SYM_CLASS_STATIC
  symTable.writeUInt8(0, 17);

  const obj = Buffer.alloc(symTablePtr + symTable.length + strTable.length);
  let o = 0;
  obj.writeUInt16LE(0x8664, o); o += 2; // IMAGE_FILE_MACHINE_AMD64
  obj.writeUInt16LE(numSections, o); o += 2;
  obj.writeUInt32LE(0, o); o += 4;
  obj.writeUInt32LE(symTablePtr, o); o += 4;
  obj.writeUInt32LE(1, o); o += 4; // one symbol
  obj.writeUInt16LE(0, o); o += 2;
  obj.writeUInt16LE(0, o); o += 2;
  const writeSection = (name, vsize, raw, rawPtr, relocOff, relocCount) => {
    obj.write(name.padEnd(8, '\0'), o, 'ascii'); o += 8;
    obj.writeUInt32LE(vsize, o); o += 4;
    obj.writeUInt32LE(0, o); o += 4;
    obj.writeUInt32LE(raw.length, o); o += 4;
    obj.writeUInt32LE(rawPtr, o); o += 4;
    obj.writeUInt32LE(relocOff, o); o += 4;
    obj.writeUInt32LE(0, o); o += 4;
    obj.writeUInt16LE(relocCount, o); o += 2;
    obj.writeUInt16LE(0, o); o += 2;
    obj.writeUInt32LE(0x40000040, o); o += 4; // INITIALIZED_DATA | MEM_READ
  };
  writeSection('.rsrc$01', rsrc.length, rsrcRaw, rawPtrRsrc, relocPtr, 1);
  writeSection('.rsrc$02', data.length, dataRaw, rawPtrData, 0, 0);
  rsrcRaw.copy(obj, rawPtrRsrc);
  dataRaw.copy(obj, rawPtrData);
  reloc.copy(obj, relocPtr);
  symTable.copy(obj, symTablePtr);
  strTable.copy(obj, symTablePtr + symTable.length);
  return obj;
}
