"""Offline checks on the real SSC and light application. No board or network needed."""
from pathlib import Path
from subprocess import run
from tempfile import TemporaryDirectory
from xml.etree import ElementTree

HERE = Path(__file__).resolve().parent
# MinGW uses relative ASCII paths even when this workspace contains Chinese names.
CODE = "../../../code"
SSC = f"{CODE}/EtherCAT/SSC"
DEVICE = f"{CODE}/EtherCAT/Device"
CASES = (
    "mapping", "commission", "dac-retry", "rgb", "six", "pulse", "wrap", "restore",
    "bad-sm", "bad-dc", "bad-wd", "bad-unclocked", "sm-stuck", "watchdog",
    "sync-loss", "miss", "exit", "late", "forbidden", "spi-loss",
)


def check(name, value, expected):
    if value != expected:
        raise ValueError(f"ESI {name}: read {value!r}, expected {expected!r}")


def number(text):
    return int(text.strip().replace("#x", "0x"), 0)


def verify_esi():
    """Check fields used by the host fixtures, independently of the compiled OD."""
    root = ElementTree.parse(HERE / DEVICE / "LustageLight.xml")
    dev = root.find("./Descriptions/Devices/Device")
    check("Vendor", number(root.findtext("Vendor/Id")), 0xfffffffe)
    kind = dev.find("Type")
    check("Product", number(kind.attrib["ProductCode"]), 0x4c495447)
    check("Revision", number(kind.attrib["RevisionNo"]), 0x20000)
    check("SyncManagers", [
        (sm.text.strip(), number(sm.attrib["StartAddress"]),
         number(sm.attrib["DefaultSize"]), number(sm.attrib["ControlByte"]),
         number(sm.attrib["Enable"])) for sm in dev.findall("Sm")
    ], [
        ("MBoxOut", 0x1000, 128, 0x26, 1), ("MBoxIn", 0x1080, 128, 0x22, 1),
        ("Outputs", 0x1100, 16, 0x64, 1), ("Inputs", 0x1400, 4, 0x20, 1),
    ])
    for tag, sm, index, obj, names in (
        ("RxPdo", 2, 0x1600, 0x7000, "ControlWord TargetCycle DutyR DutyG DutyB DutyW DutyA DutyC"),
        ("TxPdo", 3, 0x1a00, 0x6000, "StatusWord AppliedCycle"),
    ):
        pdo, = dev.findall(tag)
        check(tag, (number(pdo.findtext("Index")), number(pdo.attrib["Sm"]),
                    pdo.get("Fixed"), pdo.get("Mandatory")), (index, sm, "true", "true"))
        check(tag + " entries", [
            (number(entry.findtext("Index")), number(entry.findtext("SubIndex")),
             number(entry.findtext("BitLen")), entry.findtext("Name"), entry.findtext("DataType"))
            for entry in pdo.findall("Entry")
        ], [(obj, sub, 16, name, "UINT") for sub, name in enumerate(names.split(), 1)])
    coe = dev.find("Mailbox/CoE")
    check("remapping", (coe.get("PdoAssign"), coe.get("PdoConfig")), ("false", "false"))
    dc, = dev.findall("Dc/OpMode")
    check("DC", tuple(number(dc.findtext(tag)) for tag in
                      ("AssignActivate", "CycleTimeSync0", "ShiftTimeSync0")),
          (0x300, 4000000, 0))
    print("PASS ESI identity, SM0..3, fixed Rx/TxPDO and DC fields", flush=True)


def main():
    verify_esi()
    includes = [SSC, DEVICE, f"{CODE}/EtherCAT/Port", f"{CODE}/App", f"{CODE}/Bsp"]
    modules = ("coeappl", "ecatappl", "ecatcoe", "ecatslv", "mailbox", "objdef", "sdoserv")
    sources = [f"{SSC}/{name}.c" for name in modules] + [
        f"{DEVICE}/light_objects.c", f"{DEVICE}/light_ssc.c",
        f"{CODE}/App/light_app.c", "mock_esc.c", "integration.c",
    ]
    with TemporaryDirectory(dir=HERE, prefix="ssc-") as folder:
        exe = Path(folder) / "integration.exe"
        # SSC V5.12 writes inverted byte masks to bit fields in sdoserv.c.
        run(["gcc", "-std=c11", "-O2", "-fno-strict-aliasing", "-Wno-overflow",
             *["-I" + inc for inc in includes], *sources,
             "-o", exe.relative_to(HERE).as_posix()], cwd=HERE, timeout=90, check=True)
        # Independent processes reset all SSC static state and catch stuck loops.
        for case in CASES:
            run([str(exe), case], cwd=HERE, timeout=5, check=True)
    print(f"PASS {len(CASES)} SSC scenarios + ESI consistency")


if __name__ == "__main__":
    main()
