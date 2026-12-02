"""Index Haqi gameplay definitions for selecting NPL regression journeys."""

import argparse
import json
from pathlib import Path
from xml.etree import ElementTree as ET


def edition(root, teen):
    suffix = "_Teen" if teen else ""
    quest_file = root / ("Quests" + suffix) / "quest_list.xml"
    quests = []
    for q in ET.parse(quest_file).iterfind("Quest"):
        quests.append({
            "id": q.findtext("Id", "").strip(), "title": q.findtext("Title", "").strip(),
            "obsolete": q.findtext("Obsolesced", "").strip() == "1",
            "start_npc": q.findtext("StartNPC", "").strip(), "end_npc": q.findtext("EndNPC", "").strip(),
            "prerequisites": [n.get("id") for n in q.findall("RequestQuest/item")],
            "source": str(quest_file.relative_to(root)),
        })
    worlds = {}
    for f in sorted((root / ("WorldData" + suffix)).glob("*.xml")):
        name, _, kind = f.stem.partition(".")
        world = worlds.setdefault(name, {"definitions": [], "npcs": []})
        world["definitions"].append(str(f.relative_to(root)))
        if kind == "NPC":
            for n in ET.parse(f).iter("NPC"):
                world["npcs"].append({
                    "id": n.get("npc_id", ""), "name": n.get("name", ""),
                    "position": n.get("position", ""),
                    "script_actions": [{"label": b.get("label"), "script": b.get("loadfile"),
                                        "callback": b.get("dofunction")}
                                       for b in n.findall(".//button") if b.get("loadfile")],
                })
    cards_file = root / "Cards" / ("CardList.teen.xml" if teen else "CardList.xml")
    cards = sorted({c.attrib["datafile"] for c in ET.parse(cards_file).iter("card") if c.get("datafile")})
    return {"quests": quests, "worlds": worlds, "cards": cards}


def main():
    parser = argparse.ArgumentParser(description=__doc__)
    parser.add_argument("--paraworld-root", type=Path,
                        default=Path(__file__).resolve().parents[3] / "ParaEngine/paraworld")
    args = parser.parse_args()
    root = args.paraworld_root / "config/Aries"
    report = {name: edition(root, name == "teen") for name in ("kids", "teen")}
    guides = []
    for f in sorted((root / "MapGuides").glob("FindWorldInstance*.xml")):
        for row in ET.parse(f).iterfind("Item"):
            guides.append({k: row.findtext(k, "").strip() for k in ("Name", "Desc", "InstanceName")}
                          | {"source": str(f.relative_to(root))})
    report["instance_guides"] = guides
    print(json.dumps(report, ensure_ascii=False, indent=2))


if __name__ == "__main__":
    main()
