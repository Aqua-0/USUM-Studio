"""Exchange sequence JSON using the Pokémon BSEQ Tool 0.95 codec."""

import json
import sys
from pathlib import Path

from sesd import CmdReference, SESD


def convert(action, path):
    dictionary = Path(__file__).with_name("USUMCommandReference.json")
    reference = CmdReference(json.loads(dictionary.read_bytes()))
    if action == "import":
        document = json.loads(path.read_bytes())
        if document["Metadata"]["Game"] != "USUM":
            raise ValueError("Select a USUM sequence.")
        return SESD.from_dict(document, "USUM", reference).get_bseq()
    if action != "export":
        raise ValueError("Expected import or export.")
    sequence = SESD.from_bytes(path.read_bytes(), "USUM", reference)
    document = sequence.get_json_dict_simple(path.stem)
    text = json.dumps(document, indent=2, ensure_ascii=False, allow_nan=False)
    return (text + "\n").encode("utf-8")


if __name__ == "__main__":
    try:
        sys.stdout.buffer.write(convert(sys.argv[1], Path(sys.argv[2])))
    except Exception as exc:
        sys.stdout.buffer.write(str(exc).encode("utf-8"))
        sys.exit(1)
