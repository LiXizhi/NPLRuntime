# Building a playable Paracraft showcase

**光屿 (LightIslands)** pairs a guided film with a playable world. Both film editions have an **进入世界体验** button that opens WebParacraft in a new tab. At the dock, choose **从第 1 站出发** or press **M** for the station map.

## Published links

- [5-minute film](https://cdn.keepwork.com/paracraft/qa-reports/engine-film-20261212/islands.html#5) · [10-minute film](https://cdn.keepwork.com/paracraft/qa-reports/engine-film-20261212/islands.html#10)
- [Play 光屿 in WebParacraft](https://webparacraft.keepwork.com/?worldfile=https://cdn.keepwork.com/paracraft/qa-reports/engine-film-20261212/play/LightIslands.zip) · [Download the Keepwork CDN world archive](https://cdn.keepwork.com/paracraft/qa-reports/engine-film-20261212/play/LightIslands.zip)
- In the desktop client, extract the archive into `worlds/DesignHouse/` and run `/loadworld worlds/DesignHouse/LightIslands/`.

For a direct web launch, set `?worldfile=` to the full public CDN URL. The playable ZIP needs a single top-level folder containing `LightIslands/worldconfig.txt`, `LightIslands/tag.xml` and the remaining world files. Test it in a signed-out browser and confirm the welcome panel appears at the dock. The CDN launch works without a Keepwork project ID.

## Build the experience

1. Start a separate world. Pick one landmark for arrival and return. In LightIslands the dock overlooks a lit bridge. Put the animal garden, moving platforms, driving circuit, harbor, runway and building workshop around the lake. Give each a safe landing point and a short objective.
2. Use the [Paracraft driver](../tests/paracraft/release_qa/paracraft_driver.py) and `run_npl` for initial construction. Place persistent creatures, vehicles and contraptions. Keep the generated models under the world's `blocktemplates/`. Use each vehicle's saved chassis name with `mountVehicle`.
3. Put the MCML v2 menu and game logic in a powered NPL (Neural Parallel Language) Code Block next to a Movie Block. The player can then reopen the world without the authoring scripts. Right-click these blocks in edit mode to inspect the example.

| Block | LightIslands coordinates (X, Y, Z) | What to reuse |
| --- | --- | --- |
| Welcome sign | `19182 22 19198` | Place sign 211 facing spawn. Put `$(/sendevent LightTour)` on line one and a short invitation below. |
| Guide | `19176 21 19203` | `window()`, zone changes, ordered checkpoints and lap times |
| Movie | `19177 21 19203` | Camera and time-of-day keys, lake tour at 0–31 s, bird replay at 32–41.4 s |
| Workshop | `19261 22 19205` | Build a roof layer by layer, checking `getBlock(...) == 0` before placing each tile |

## Let visitors set the pace

Call `welcome()` when the Code Block starts and register `registerBroadcastEvent("LightTour",welcome)` so clicking the sign reopens the same MCML v2 panel. Keep an ordered table of stops with a title, goal, controls and an action. Route the map, previous, next and replay buttons through one `visit(index)` function. At the final stop, send the player back to the dock. Let them choose when to leave each activity.

## Check before sharing

- Set spawn with `/sethome 19179 21 19200` using your own block coordinates. `GameLogic.SetHomePosition` expects real coordinates. Mixing them put the player 768 blocks away in this example.
- Test both natural playback completion and switching zones mid-tour. Stop the movie, call `focus("player")` and reset the camera. Increment a session counter on every switch so an earlier timer cannot interrupt the next ride.
- Test both direct launch (`world=worlds/DesignHouse/LightIslands/`) and switching from the startup screen. Close the login UI twice, then check the moving platforms, dominoes and vehicles. Save a disposable copy and reopen it. LightIslands should retain all 74 LiveModel entities.
- Run `/save`, zip the world folder with its name preserved, and reopen an extracted copy in a clean client. Check spawn, menu startup, vehicle movement and platform carry. For footage, verify `/shader 10` in the running world and inspect the waterline frame by frame for flashes.
