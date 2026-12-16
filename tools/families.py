"""families.py - RetroGPU's device families' names (docs/families.md) for the conformance runners.

The owner renamed the families on 2026-12-15 to vendor-level names (virge -> s3, sis6326 -> sis, pm2 -> 3dlabs,
tnt2 -> nvidia, r128 -> rage). A conformance card class is a drawing back end's name (nv11, nv30, radeon, savage...),
so the TNT-era class is its back end's, "riva". The old class names stay accepted (bench.local.toml's card, --card,
MGA_CARD), with a note.
"""
import sys

# A card class's old name -> its name now.
OLD_CLASS = {"virge": "s3", "sis6326": "sis", "pm2": "3dlabs", "tnt2": "riva", "r128": "rage"}

# Loop A's emulated cards (tools/loopa/run.py's CARDS) whose class has another name: 86Box's ViRGE/DX draws as "s3".
LOOPA_CLASS = {"virge": "s3"}
# A class Loop A runs on the card 86Box emulates for it (make conform CARD=s3: the ViRGE/DX).
LOOPA_CARD = {"s3": "virge"}


def card_class(card):
    """The manifests' class of a card or class name (Loop A's ViRGE/DX: s3; an old name: its name now)."""
    return LOOPA_CLASS.get(card, OLD_CLASS.get(card, card))


def loopa_card(card):
    """Loop A's card (tools/loopa/run.py --card) for a card or class name."""
    return LOOPA_CARD.get(card, card)


def renamed(card, where):
    """A class named where a class is meant (a bench PC's card, --card): an old name's name now, with one note line."""
    if card in OLD_CLASS:
        print("note: card class %s (%s) is %s since the families' rename (docs/families.md)" % (card, where, OLD_CLASS[card]),
              file=sys.stderr, flush=True)
        return OLD_CLASS[card]
    return card
