"""A preset from a test log's state.xml with the host's LFOs moved into the plug-in (2026-11-13).

The user drove fifteen parameters from four Max for Live LFO devices (ARCHITECTURE 13.16, 13.18):
two smooth random ones and two stepping ones, 8.61 changes a second, each mapped to several
parameters. This writes the same thing with the plug-in's own LFOs and matrix: the state the log
began with, the fifteen parameters at the middle of the range each was swept over, four LFOs, and
fifteen slots.

Usage: python preset_from_log.py <a test log's folder> <out.tynpreset>

The container is the plug-in's (ProcessorShared.h, writeContainer): "GSSP", a version, the XML's
length and bytes, the number of samples kept with it (none: the samples loaded stay).
"""
import struct
import sys
import xml.etree.ElementTree as ET

RATE_HZ = 8.61           # 0.1161 s a step in the log
SMOOTH, STEPS = 4, 3     # gssmod::LfoShape
FX_MASTER_1 = 39         # gssmod::fxMaster1; then Stretch, Strip, Excite, Disperse, Prism, Ratchet, Crush, Zip, Jump
TARGET = {"position": 0, "speed": 1, "shape": 3, "grainLength": 4, "density": 5, "snap": 6,
          "fxStretchMaster": FX_MASTER_1 + 0, "fxStripMaster": FX_MASTER_1 + 1, "fxExciteMaster": FX_MASTER_1 + 2,
          "fxDisperseMaster": FX_MASTER_1 + 3, "fxPrismMaster": FX_MASTER_1 + 4, "fxRatchetMaster": FX_MASTER_1 + 5,
          "fxCrushMaster": FX_MASTER_1 + 6, "fxZipMaster": FX_MASTER_1 + 7, "fxJumpMaster": FX_MASTER_1 + 8}


def skewed(lo, hi, skew):
    """The parameter's value at a place 0..1 of its range (juce::NormalisableRange with a skew)."""
    return lambda p: lo + (hi - lo) * p ** (1.0 / skew)


VALUE_AT = {"position": skewed(0.0, 100.0, 1.0), "speed": skewed(0.0, 4.0, 0.5), "shape": skewed(0.0, 1.0, 1.0),
            "grainLength": skewed(0.25, 4.0, 0.5), "density": skewed(0.25, 8.0, 0.5), "snap": skewed(0.0, 100.0, 1.0)}
for name in TARGET:
    if name.startswith("fx"):
        VALUE_AT[name] = skewed(0.0, 200.0, 1.0)

# Each device as the log shows it: its shape, the reach of what it drove (0..1 of each range), its parameters.
LFOS = [
    (SMOOTH, 0.000, 1.000, ["snap", "speed", "fxExciteMaster", "fxJumpMaster"]),
    (SMOOTH, 0.000, 1.000, ["fxDisperseMaster", "fxPrismMaster", "fxRatchetMaster"]),
    (STEPS, 0.003, 0.868, ["density", "grainLength", "shape", "fxStripMaster", "fxZipMaster"]),
    (STEPS, 0.000, 1.000, ["position", "fxStretchMaster", "fxCrushMaster"]),
]


def main(log, out):
    tree = ET.parse(log + "/state.xml")
    root = tree.getroot()
    params = {p.get("id"): p for p in root.iter("PARAM")}

    def put(name, value):
        if name not in params:
            raise SystemExit("the state has no parameter " + name)
        params[name].set("value", repr(float(value)))

    slot = 0
    for k, (shape, low, high, names) in enumerate(LFOS, start=1):
        put("lfo%dShape" % k, shape)
        put("lfo%dRate" % k, RATE_HZ)
        put("lfo%dSync" % k, 0)
        put("lfo%dRetrigger" % k, 0)  # running free, as the devices did
        middle, depth = 0.5 * (low + high), 50.0 * (high - low)
        for name in names:
            slot += 1
            put(name, round(VALUE_AT[name](middle), 3))
            put("mod%dSource" % slot, k)           # gssmod::Source::lfo1 is 1
            put("mod%dTarget" % slot, TARGET[name])
            put("mod%dDepth" % slot, round(depth, 1))
    for rest in range(slot + 1, 17):
        put("mod%dSource" % rest, 0)
        put("mod%dDepth" % rest, 0)
    root.set("kind", "preset")
    root.set("stateVersion", "3")
    root.set("withSample", "0")
    text = ET.tostring(root, encoding="unicode").replace("\r", "").replace("\n", "")
    data = text.encode("utf-8")
    with open(out, "wb") as f:
        f.write(b"GSSP" + struct.pack("<i", 1) + struct.pack("<i", len(data)) + data + struct.pack("<i", 0))
    print("%d slots, %d bytes: %s" % (slot, len(data) + 16, out))


if __name__ == "__main__":
    main(sys.argv[1], sys.argv[2])
