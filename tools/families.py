"""families.py - RetroGPU's device families' names (docs/families.md) for the conformance runners.

The owner renamed the families on 2026-12-15 to vendor-level names (virge -> s3, sis6326 -> sis, pm2 -> 3dlabs,
tnt2 -> nvidia, r128 -> rage). A conformance card class is a drawing back end's name (nv11, nv30, radeon, savage...),
so the TNT-era class is its back end's, "riva".
"""

# Loop A's emulated cards (tools/loopa/run.py's CARDS) whose class has another name: 86Box's ViRGE/DX draws as "s3".
LOOPA_CLASS = {"virge": "s3"}
# A class Loop A runs on the card 86Box emulates for it (make conform CARD=s3: the ViRGE/DX).
LOOPA_CARD = {"s3": "virge"}


def card_class(card):
    """The manifests' class of a card or class name (Loop A's ViRGE/DX: s3)."""
    return LOOPA_CLASS.get(card, card)


def loopa_card(card):
    """Loop A's card (tools/loopa/run.py --card) for a card or class name."""
    return LOOPA_CARD.get(card, card)
