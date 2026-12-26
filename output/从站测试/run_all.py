"""Rebuild native tests, exercise the real SSC, optionally verify the Keil image."""
import argparse
from pathlib import Path
import re
import subprocess
import sys
from tempfile import TemporaryDirectory

HERE = Path(__file__).resolve().parent
CODE = HERE.parents[1] / 'code'


def run(*cmd, cwd=HERE):
    subprocess.run(cmd, check=True, cwd=cwd)


def native(test, sources, includes=()):
    with TemporaryDirectory(dir=HERE / test) as folder:
        binary = Path(folder) / (test + '.exe')
        run('gcc', '-std=c99', '-O2', '-Wall', '-Wextra', '-Werror',
            '-I.', '-I../../../code/App', '-I../../../code/Bsp',
            *('-I../../../code/' + inc for inc in includes), 'test_' + test + '.c',
            *(CODE / src for src in sources), '-o', binary, cwd=HERE / test)
        run(binary, cwd=HERE / test)


def check_image():
    folder = CODE / 'MDK-ARM/code'
    symbols = (folder / 'code.map').read_text(encoding='latin1')
    image = {}
    high = 0
    for line in (folder / 'code.hex').read_text().splitlines():
        record = bytes.fromhex(line[1:])
        assert line.startswith(':') and len(record) == record[0] + 5 and not sum(record) % 256
        if record[3] == 4:
            high = int.from_bytes(record[4:-1], 'big') << 16
        elif record[3] == 0:
            address = high + int.from_bytes(record[1:3], 'big')
            for offset, byte in enumerate(record[4:-1]):
                image[address + offset] = byte
    assert min(image) == 0x08000000 and max(image) < 0x08100000

    def address(name):
        match = re.search(r'^ +'+name+r' +(0x\w+) +(?:Thumb Code|Data) +(\d+)', symbols, re.M)
        assert match, name
        return int(match[1], 16), int(match[2])

    for name in ('ApplicationObjDic', 'Light_OnSync', 'LightSsc_Start', 'PDI_Isr',
                 'Sync0_Isr', 'MainInit', 'MainLoop', 'ECAT_CheckTimer', 'HW_EscRead',
                 'APPL_OutputMapping', 'APPL_InputMapping'):
        address(name)
    for irq, name in [(7,'EXTI1'), (28,'TIM2'), (54,'TIM6_DAC'), (55,'TIM7'), (68,'DMA2_Stream5')]:
        offset = min(image) + 4 * (16 + irq)
        data = bytes(image[offset + i] for i in range(4))
        assert int.from_bytes(data, 'little') == address(name + '_IRQHandler')[0], name
    buf, size = address('wave')
    assert size == 32008 and 0x20000000 <= buf and buf + size <= 0x20020000
    print(f'PASS HEX + Keil map, vectors, SSC and DMA SRAM: {buf:#x} ({size} bytes)')


if __name__ == '__main__':
    if not __debug__:
        raise RuntimeError('Enable Python assertions')
    parser = argparse.ArgumentParser(description=__doc__)
    parser.add_argument('--image', action='store_true', help='Check MDK-ARM/code/code.hex and code.map')
    args = parser.parse_args()
    run(sys.executable, CODE / 'Tools/import_ssc.py', '--check')
    native('auxiliary', [])
    native('pwm', ['Bsp/light_pwm.c', 'Bsp/light_wave.c', 'Bsp/light_dac.c'])
    native('app', ['App/light_app.c'])
    native('port', [], ['EtherCAT/Port', 'EtherCAT/SSC', 'EtherCAT/Device'])
    run(sys.executable, HERE / 'ssc/run.py')
    if args.image:
        check_image()
    print('All requested offline tests passed.')
