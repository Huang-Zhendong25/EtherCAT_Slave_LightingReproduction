"""Stage the licensed ET9300 5.12 stack locally. No network, GUI or SII writes."""
from pathlib import Path
import argparse
import hashlib
import re

ROOT = Path(__file__).resolve().parents[1]
DEFAULT = ROOT.parent / "SSC/SSCtool/SSC_V5i12/SSC_V5i12/SlaveFiles/src"
DEST = ROOT / "EtherCAT/SSC"
CORE = ("coeappl", "ecatappl", "ecatcoe", "ecatslv", "mailbox", "objdef", "sdoserv")
# 使用完整包，避免混入为其他控制板裁剪过的示例。授权文件只在本地生成。
FILES = ["applInterface.h", "esc.h", "ecat_def.h", "el9800hw.h"] + [
    name + suffix for name in CORE for suffix in (".c", ".h")
]


def hardware_header(text):
    # 保留原始许可声明和 SSC 的通用接口，从本地包中提取所需行。
    # 不引入 EL9800 示例板的 PIC 寄存器、定时器或中断配置。
    notice, end, _ = text.partition("*/")
    if not end or "Beckhoff" not in notice:
        raise ValueError("Missing SSC license notice in el9800hw.h")
    declarations, macros = [], []
    for line in text.splitlines():
        if re.match(r"^PROTO \w+ HW_(Init|Release|GetALEventRegister|EscRead|EscWrite)", line):
            declarations.append(line[len("PROTO "):])
        if re.match(r"^#define\s+(ESC_RD\b|ESC_WR\b|HW_Esc(Read|Write)(Byte|Word|DWord|MbxMem))", line):
            # PDI_Isr 和 Sync0_Isr 均由主循环调用，选取共用普通读写函数的宏。
            if not re.search(r"\bHW_Esc(Read|Write)Isr\(", line):
                macros.append(line)
    if len(declarations) != 8 or len(macros) != 16:
        raise ValueError("Unexpected el9800hw.h interface in SSC source package")
    return "\n".join([
        notice + end, "#ifndef LIGHT_SSC_EL9800HW_H", "#define LIGHT_SSC_EL9800HW_H",
        '#include "esc.h"', '#include "ssc_port.h"',
        "#ifdef __cplusplus", 'extern "C" {', "#endif", *declarations,
        "#ifdef __cplusplus", "}", "#endif", *macros, "#endif", "",
    ])


def adapt(name, raw):
    """Keep original license notices and byte encoding. No vendor files edited in place."""
    text = raw.decode("latin1").replace("\r\n", "\n")
    if "Beckhoff" not in text:
        raise ValueError("Unexpected stack file: " + name)
    if name == "el9800hw.h":
        text = hardware_header(text)
    if name == "coeappl.c":
        # 0x1C00 的四个 U8 存在两个 UINT16 中。F407 按低字节先响应单项 SDO。
        # 返回次序为邮箱出、邮箱入、RxPDO、TxPDO，不能把 SM2/3 方向对调。
        source = "TOBJ1C00 sSyncmanagertype = {0x04, {0x0102, 0x0304}};"
        if text.count(source) != 1:
            raise ValueError("Unexpected SSC 0x1C00 layout, check byte order")
        text = text.replace(source, "TOBJ1C00 sSyncmanagertype = {0x04, {0x0201, 0x0403}};")
    if name == "ecat_def.h":
        for key, version in [("MAJOR", "5"), ("MINOR", "12")]:
            if not re.search(r"#define\s+SSC_VERSION_" + key + r"\s+" + version + r"\b", text):
                raise ValueError("Expected the unfiltered Beckhoff SSC v5.12 source package")
        # 先包含项目配置，再让 SSC 为未指定的选项填入默认值。
        text = text.replace("#define _ECATDEF_H_", '#define _ECATDEF_H_\n#include "ssc_config.h"', 1)
        assert '#include "ssc_config.h"' in text
    if name in ("sdoserv.h", "sdoserv.c"):
        # 显式声明无参数原型，消除 ARMCC 5 的旧式声明警告。
        text = text.replace("SODS_ClearPendingResponse()", "SODS_ClearPendingResponse(void)")
    if name == "ecatslv.h":
        # 在 SSC 预留的硬件扩展点引入适配后的接口，SPI 由 et1100.c 实现。
        hook = "/*CODE_INSERT_START (HW_ACCESS_FILE)*/"
        if text.count(hook) != 1:
            raise ValueError("Missing SSC custom hardware hook")
        text = text.replace(hook, hook + '\n#include "el9800hw.h"')
    if name == "ecatslv.c":
        # SPI 故障时要能退出 SM 启停等待循环。原文件有三种访问宽度，
        # 每种各有使能和停用两处，本工程只编译字节访问分支。
        for op in ("Enable", "Disable"):
            title = "void " + op + "SyncManChannel(UINT8 channel)\n{"
            assert text.count(title) == 1
            text = text.replace(title, title + "\n    UINT16 lightRetries = 64;")
        text, count = re.subn(
            r"(do\n    \{\n)(        HW_EscRead(?:DWord|Word|Byte)\(smStatus,)",
            r"\1        if (EscPort_Failed() || --lightRetries == 0) { EscPort_Abort(); return; }\n\2",
            text)
        if count != 6:
            raise ValueError("Unexpected SM handling. Use SlaveFiles/src, not the filtered SSC/src.")
    return text.encode("latin1")


def main():
    parser = argparse.ArgumentParser(description=__doc__)
    parser.add_argument("source", type=Path, nargs="?", default=DEFAULT)
    parser.add_argument("--check", action="store_true", help="Compare only")
    args = parser.parse_args()
    if args.source.resolve() == DEST.resolve():
        parser.error("source must be the original SlaveFiles/src")
    source = {name: (args.source / name).read_bytes() for name in FILES}
    staged = {name: adapt(name, raw) for name, raw in source.items()}
    # 摘要标识原始文件集。--check 另将适配结果与本地副本逐字节比较。
    signature = hashlib.sha256(b''.join(source[n] for n in sorted(FILES))).hexdigest()
    if not args.check:
        DEST.mkdir(parents=True, exist_ok=True)
    for name, raw in staged.items():
        path = DEST / name
        if args.check:
            if not path.exists() or raw != path.read_bytes():
                raise SystemExit("Missing/different SSC file: " + name)
        else:
            path.write_bytes(raw)
    print("SSC 5.12: %d files, original set sha256 %s" % (len(staged), signature))


if __name__ == "__main__":
    main()
