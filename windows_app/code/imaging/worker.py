"""One isolated job at a time. Only the GUI's private temporary directory is writable."""
import json
from pathlib import Path
import sys


def emit(**data):
    print(json.dumps(data, ensure_ascii=True), flush=True)


def main():
    work = Path(sys.argv[1])
    request = json.loads((work / "request.json").read_text(encoding="utf8"))

    def progress(text):
        emit(progress=text)

    if request["kind"] == "sample":
        from .sampling import sample
        sample(request, work, progress)
    elif request["kind"] == "mix":
        from .mixing import compile_program
        compile_program(request, work, progress)
    else:
        raise ValueError("任务类型不支持")


if __name__ == "__main__":
    try:
        main()
    except Exception as exc:
        emit(error=f"{type(exc).__name__}  {exc}")
        sys.exit(1)
