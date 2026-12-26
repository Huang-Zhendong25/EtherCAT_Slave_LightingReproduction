"""LustageLight / DPORT V2 审核工具。无 Qt、网络或硬件依赖，所有函数只处理内存数据。"""
from dataclasses import dataclass
from hashlib import sha256
from pathlib import Path
import re
from struct import pack, unpack_from
from typing import Dict, Tuple
from xml.etree import ElementTree as ET


ASSET = Path(__file__).resolve().parents[1] / "assets" / "LustageLight.xml"
IDENTITY = (0xFFFFFFFE, 0x4C495447, 0x00020000)
LENGTH = 2048
CONFIG = bytes.fromhex("05 0E 03 44 0A 00 00 00 00 00")
SM = ((0x1000, 128, 0x26), (0x1080, 128, 0x22), (0x1100, 16, 0x64), (0x1400, 4, 0x20))
MAILBOX = (0x1000, 128, 0x1080, 128, 4)
PDO = {50: (0x1A00, 3, 0x6000, ("StatusWord", "AppliedCycle")),
       51: (0x1600, 2, 0x7000, ("ControlWord", "TargetCycle", "DutyR", "DutyG",
                                "DutyB", "DutyW", "DutyA", "DutyC"))}
CATEGORIES = {10: "Strings", 30: "General", 40: "FMMU", 41: "SM",
              50: "TxPDO", 51: "RxPDO", 60: "DC"}


class ReviewError(ValueError):
    """包含可直接显示给操作者的说明。"""


def require(condition, message):
    if not condition:
        raise ReviewError(message)


def read_bytes(path, limit=65536):
    with Path(path).open("rb") as f:
        raw = f.read(limit + 1)
    require(0 < len(raw) <= limit, f"文件为空或超过 {limit} 字节。")
    return raw


def digest(raw):
    return sha256(raw).hexdigest()


def crc8(data):
    """仅校验 SII 前 14 字节。整片另用 SHA-256 比对。"""
    crc = 0xFF
    for x in data:
        crc ^= x
        for _ in range(8):
            crc = ((crc << 1) ^ (0x07 if crc & 0x80 else 0)) & 0xFF
    return crc


def _one(node, tag):
    items = node.findall(tag)
    require(len(items) == 1, f"ESI 应有且只有一项 {tag}。")
    return items[0]


def _text(node, tag):
    element = _one(node, tag)
    require(not len(element), f"ESI 的 {tag} 不应包含子项。")
    return (element.text or "").strip()


def _n(value):
    value = (value or "").strip()
    require(re.fullmatch(r"(?:#x[0-9a-fA-F]{1,8}|[0-9]{1,10})", value),
            "ESI 缺失数值或存在非法整数。")
    return int(value[2:], 16) if value.startswith("#x") else int(value)


@dataclass(frozen=True)
class Esi:
    raw: bytes


def parse_esi(raw: bytes) -> Esi:
    """确认固定产品的 XML 语义。不会把第三方 ESI 默认为本产品。"""
    require(0 < len(raw) <= 512 * 1024, "ESI 必须在 512 KiB 以内。")
    try:
        xml = raw.decode("utf-8-sig")
        require("\0" not in xml and not re.search(r"<!\s*(?:ENTITY|DOCTYPE)", xml, re.I),
                "ESI 禁止 DTD、实体声明和空字节。")
        root = ET.fromstring(xml)
    except (UnicodeError, ET.ParseError) as e:
        raise ReviewError(f"无法读取 UTF-8 XML。{e}") from e
    require(root.tag == "EtherCATInfo" and root.get("Version") == "1.6",
            "需要 EtherCATInfo 1.6。")
    vendor = _n(_text(_one(root, "Vendor"), "Id"))
    desc = _one(root, "Descriptions")
    device = _one(_one(desc, "Devices"), "Device")
    product = _one(device, "Type")
    require((vendor, _n(product.get("ProductCode")), _n(product.get("RevisionNo"))) == IDENTITY
            and _text(device, "Type") == "LustageLight" and device.get("Physics") == "YY",
            "厂商、产品、修订、类型或物理端口与 LustageLight V2 不符。")
    require([x.tag for x in device] == ["Type", "Name", "GroupType", "Profile",
            "Fmmu", "Fmmu", "Fmmu", "Sm", "Sm", "Sm", "Sm", "RxPdo", "TxPdo",
            "Mailbox", "Dc", "Eeprom"], "设备包含不支持的项目，或缺少项目。")
    require(_text(device, "Name") == "LustageLight" and
            _text(device, "GroupType") == "LustageLighting" and
            _text(_one(device, "Profile"), "ProfileNo") == "0", "设备名称、组或 Profile 不符。")
    require([(e.text or "").strip() for e in device.findall("Fmmu")] ==
            ["Outputs", "Inputs", "MBoxState"], "FMMU 顺序不符。")
    for i, sm in enumerate(device.findall("Sm")):
        triple = tuple(_n(sm.get(k)) for k in ("StartAddress", "DefaultSize", "ControlByte"))
        require(triple == SM[i] and sm.get("Enable") == "1" and
                (sm.text or "").strip() == ("MBoxOut", "MBoxIn", "Outputs", "Inputs")[i],
                f"SM{i} 地址、长度、方向、使能或控制字节不符。")
        if i < 2:
            require(sm.get("MinSize") == sm.get("MaxSize") == "128", "邮箱必须固定为 128 B。")
    for cat, (index, sm, base, names) in PDO.items():
        tag = "RxPdo" if cat == 51 else "TxPdo"
        p = _one(device, tag)
        entries = p.findall("Entry")
        require(_n(_text(p, "Index")) == index and _n(p.get("Sm")) == sm
                and p.get("Fixed") == p.get("Mandatory") == "true"
                and len(entries) == len(names), f"{tag} 映射、数量或固定属性不符。")
        for sub, (entry, name) in enumerate(zip(entries, names), 1):
            require((_n(_text(entry, "Index")), _n(_text(entry, "SubIndex")),
                     _n(_text(entry, "BitLen")), _text(entry, "DataType"),
                     _text(entry, "Name")) == (base, sub, 16, "UINT", name),
                    f"{tag} 第 {sub} 项应为 {name}，请核对字节顺序和类型。")
    mb = _one(device, "Mailbox")
    require(mb.get("DataLinkLayer") == "true" and len(mb) == 1 and
            _one(mb, "CoE").attrib == dict(SdoInfo="true", PdoAssign="false", PdoConfig="false",
                                           CompleteAccess="false", SegmentedSdo="true"),
            "邮箱或 CoE 属性与固件不符。")
    dc = _one(_one(device, "Dc"), "OpMode")
    require(tuple(_n(_text(dc, tag)) for tag in ("AssignActivate", "CycleTimeSync0",
            "ShiftTimeSync0")) == (0x300, 4000000, 0)
            and len(dc) == 5 and not _one(dc, "CycleTimeSync0").attrib,
            "必须使用 SYNC0、4 ms 固定周期和零移相。")
    ee = _one(device, "Eeprom")
    require(len(ee) == 2 and _n(_text(ee, "ByteSize")) == LENGTH and
            "".join(_text(ee, "ConfigData").split()).upper() == CONFIG.hex().upper(),
            "仅支持本项目的 2048 B、05 0E 03 44 配置。")
    return Esi(raw)


@dataclass(frozen=True)
class Sii:
    raw: bytes
    categories: Dict[int, bytes]
    errors: Tuple[str, ...]

    @property
    def identity(self):
        return unpack_from("<III", self.raw, 16)

    @property
    def mailbox(self):
        return unpack_from("<5H", self.raw, 48)

    @property
    def serial(self):
        return unpack_from("<I", self.raw, 28)[0]

    @property
    def alias(self):
        return unpack_from("<H", self.raw, 8)[0]


def inspect(raw: bytes) -> Sii:
    """无效的完整读回也允许留档。仅 errors 为空且通过型号审查时允许生成。"""
    require(128 <= len(raw) <= 65536, "需要含完整 128 B 头的 SII 二进制，最大 64 KiB。")
    errors = []
    words, version = unpack_from("<HH", raw, 124)
    if (words + 1) * 128 != len(raw):
        errors.append("文件长度和容量字不一致")
    if version != 1:
        errors.append("非 SII 版本 1")
    if crc8(raw[:14]) != raw[14] or raw[15] != 0:
        errors.append("配置区 CRC 或保留字节异常")
    categories = {}
    p = 128
    while p + 2 <= len(raw):
        tag = unpack_from("<H", raw, p)[0]
        if tag == 0xFFFF:
            if set(raw[p + 2:]) - {0, 255}:
                errors.append("结束标记后有未识别数据")
            break
        if p + 4 > len(raw):
            errors.append("类别头截断")
            break
        size = unpack_from("<H", raw, p + 2)[0] * 2
        p += 4
        if tag in categories or not size or p + size > len(raw):
            errors.append(f"类别 {tag} 重复、长度为零或越界")
            break
        categories[tag] = raw[p:p + size]
        p += size
    else:
        errors.append("缺少 SII 结束标记")
    return Sii(bytes(raw), categories, tuple(errors))


def _template(sii):
    require(not sii.errors, "，".join(sii.errors))
    require(len(sii.raw) == LENGTH and sii.raw[:8] == CONFIG[:8],
            "实装容量或 PDI、SYNC 设置与参考不同，保留备份并先核对模块。")
    require(all(n not in (0, 0xFFFFFFFF) for n in sii.identity[:2]),
            "无法识别原始厂商或产品。")
    require(not any(sii.raw[40:48]) and sii.mailbox == MAILBOX,
            "仅支持无引导邮箱、0x1000 和 0x1080 两个 128 B CoE 邮箱的原板。")
    cats = sii.categories
    require({10, 30, 40, 41} <= set(cats) <= set(CATEGORIES),
            "缺少必要的标准类别，或含有不支持的私有类别，不能安全重建。")
    require(len(cats[30]) == 32 and cats[30][16:18] == b"\x11\x00"
            and cats[30][5] & 1 and not any(cats[30][6:11]),
            "需要两路 MII 且只启用 CoE 的标准通用类别。")
    require(cats[40] in (b"\x01\x02\x03\x00", b"\x01\x02\x03\xff"),
            "原始 FMMU 与三项固定配置不兼容。")
    require(len(cats[41]) == 32 and cats[41][7::8] == bytes((1, 2, 3, 4))
            and tuple(unpack_from("<HH", cats[41], off) for off in (0, 8)) ==
            (MAILBOX[:2], MAILBOX[2:4]), "原板应有四个 SM，邮箱与固定区一致。")
    for i, (address, _, control) in enumerate(SM):
        actual, length, flags, status, enable = unpack_from("<HHBBB", cats[41], i * 8)
        limit = SM[i + 1][0] if i < 3 else 0x3000
        buffers = 1 if i < 2 else 3
        require(actual == address and flags == control and status == 0
                and (enable == 1 or (i >= 2 and enable == 0))
                and actual + length * buffers <= limit,
                f"原板 SM{i} 与本型号的物理内存布局不符。")
    names = cats[10]
    pos = 1
    for _ in range(names[0]):
        require(pos < len(names), "原始字符串表截断。")
        pos += 1 + names[pos]
    require(pos <= len(names) <= pos + 1 and max(cats[30][:4]) <= names[0],
            "原始字符串表长度或引用错误。")
    for tag in (50, 51):
        data = cats.get(tag, b"")
        pos = 0
        while pos < len(data):
            require(pos + 8 <= len(data), "原 PDO 类别不完整。")
            count = data[pos+2]
            pos += 8 * (1 + count)
            require(pos <= len(data), "原 PDO 条目越界。")
    if 60 in cats:
        require(len(cats[60]) % 24 == 0, "原 DC 类别长度不支持。")


def _sm_table():
    return b"".join(pack("<HHBBBB", address, size, control, 0, 1, i)
                    for i, (address, size, control) in enumerate(SM, 1))


def _pdo_table(tag):
    idx, sm, base, names = PDO[tag]
    # Mandatory + Fixed, 名称索引 0，主站可从 ESI 或 CoE 获得条目名称。
    header = pack("<HBBBBH", idx, len(names), sm, 0, 0, 0x11)
    return header + b"".join(pack("<HBBBBH", base, i, 0, 6, 16, 0)
                             for i in range(1, len(names)+1))


def _dc_table():
    # 单个固定周期的 SYNC0，shift、倍频、SYNC1 均不用。
    return pack("<Iii hHh BB 4x", 4000000, 0, 0, 0, 0x0300, 0, 3, 4)


def _categories(template):
    strings = [b"LustageLighting", b"LustageLight", b"DC", b"SYNC0 4 ms"]
    names = bytes([len(strings)]) + b"".join(bytes([len(s)]) + s for s in strings)
    general = bytearray(template.categories[30])
    # 名称、CoE SDO/信息服务、Mailbox DataLinkLayer，保留物理端口及电流描述。
    general[:12] = bytes([1, 0, 2, 2, 0, 3, 0, 0, 0, 0, 0, 4])
    return {10: names + b"\0" * (len(names) & 1), 30: bytes(general),
            40: bytes((1, 2, 3, 0)), 41: _sm_table(), 50: _pdo_table(50),
            51: _pdo_table(51), 60: _dc_table()}


def _render(esi: Esi, backup: bytes) -> bytes:
    parse_esi(esi.raw)
    source = inspect(backup)
    _template(source)
    # 仅修改身份和已识别的应用类别。保留别名、序列号、配置区和保留区的原始字节。
    out = bytearray(backup[:128])
    out[16:28] = pack("<III", *IDENTITY)
    for tag, data in _categories(source).items():
        out.extend(pack("<HH", tag, len(data) // 2))
        out.extend(data)
    require(len(out) + 2 <= LENGTH, "类别区超过实物容量。")
    out.extend(b"\xff" * (LENGTH - len(out)))
    return bytes(out)


def verify(esi: Esi, backup: bytes, candidate: bytes) -> Sii:
    """只接受可以逐字节复现的镜像，拒绝来自其他模块的候选。"""
    target = inspect(candidate)
    _template(target)
    require(target.identity == IDENTITY and target.raw[:16] == backup[:16] and
            target.raw[28:128] == backup[28:128], "候选身份、配置区或保留字段错误。")
    require(target.raw == _render(esi, backup), "候选与原板及 ESI 推导的镜像不一致。")
    return target


def build(esi: Esi, backup: bytes) -> Sii:
    return verify(esi, backup, _render(esi, backup))


def fields(sii: Sii) -> dict:
    """即使类别截断，也可显示已知字段并留存原始备份。"""
    categories = sii.categories
    out = dict(zip(("厂商 ID", "产品码", "修订号"), (f"0x{i:08X}" for i in sii.identity)))
    out["容量"] = f"{len(sii.raw)} B"
    out["PDI / SYNC"] = sii.raw[:8].hex(" ").upper()
    out["别名"] = str(sii.alias)
    out["序列号"] = f"0x{sii.serial:08X}"
    out["邮箱"] = "{:04X}/{} · {:04X}/{} · {:04X}".format(*sii.mailbox)
    out["FMMU"] = categories.get(40, b"").hex(" ").upper() or "缺失"
    sm = categories.get(41, b"")
    for i in range(4):
        out[f"SM{i}"] = ("0x{:04X} / {} B / 0x{:02X}".format(*unpack_from("<HHB", sm, 8*i))
                         if len(sm) >= 8*(i+1) else "缺失")
    for tag, name in ((51, "RxPDO"), (50, "TxPDO")):
        p = categories.get(tag, b"")
        out[name] = ("0x{:04X} · {} 项 · SM{}".format(*unpack_from("<HBB", p))
                     if len(p) >= 8 else "缺失")
        if p and p != _pdo_table(tag):
            out[name] += " *"
    dc = categories.get(60, b"")
    out["DC"] = ("{} ns · 0x{:04X}".format(*unpack_from("<I10xH", dc))
                 if len(dc) >= 24 else "未描述")
    return out


def expected_fields() -> dict:
    out = dict(zip(("厂商 ID", "产品码", "修订号"), (f"0x{i:08X}" for i in IDENTITY)))
    out.update({"容量": "2048 B", "PDI / SYNC": CONFIG[:8].hex(" ").upper(),
                "别名": "沿用原板", "序列号": "沿用原板",
                "邮箱": "1000/128 · 1080/128 · 0004", "FMMU": "01 02 03 00"})
    for i, entry in enumerate(SM):
        out[f"SM{i}"] = "0x{:04X} / {} B / 0x{:02X}".format(*entry)
    out.update({"RxPDO": "0x1600 · 8 项 · SM2", "TxPDO": "0x1A00 · 2 项 · SM3",
                "DC": "4000000 ns · 0x0300"})
    return out
