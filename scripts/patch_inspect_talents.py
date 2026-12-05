"""Load the shared capstone renderer before the inspect talent pane refreshes."""

from argparse import ArgumentParser
from pathlib import Path


def main():
    parser = ArgumentParser(description=__doc__)
    parser.add_argument("source", type=Path, help="Extracted InspectTalentFrame.lua")
    parser.add_argument("output", type=Path, help="InspectTalentFrame.lua for the client patch")
    args = parser.parse_args()
    source = args.source.read_bytes()
    newline = b"\r\n" if b"\r\n" in source else b"\n"
    refresh = b"function InspectTalentFrame_Refresh()" + newline
    if source.count(refresh) != 1 or b'TalentFrame_LoadUI();' in source:
        parser.error("expected one unpatched InspectTalentFrame_Refresh function")

    load_renderer = newline.join((
        b'\t-- The shared capstone renderer is installed by the load-on-demand talent UI.',
        b'\tif ( not IsAddOnLoaded("Blizzard_TalentUI") ) then',
        b'\t\tTalentFrame_LoadUI();',
        b'\tend',
        b'',
    ))
    args.output.parent.mkdir(parents=True, exist_ok=True)
    args.output.write_bytes(source.replace(refresh, refresh + load_renderer, 1))


if __name__ == "__main__":
    main()
