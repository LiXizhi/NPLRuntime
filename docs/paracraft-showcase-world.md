# Building a playable Paracraft showcase

**光屿 (LightIslands)** pairs a guided film with places the player can explore. If the example is installed, run `/loadworld worlds/DesignHouse/LightIslands/` and choose **从第 1 站出发** at the dock. Press **M** for the station map. The world and its ZIP are local artifacts.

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
- For a cold start, pass `world=worlds/DesignHouse/LightIslands/` at launch or wait for startup to finish before loading. During testing, switching worlds while the client was still starting left moving platforms and vehicles invisible. Reopen the world before saving if this happens. Check model counts against the original archive.
- Run `/save`, zip the world contents with `tag.xml` at the archive root, and reopen an extracted copy in a clean client. Check spawn, menu startup, vehicle movement and platform carry. For footage, verify `/shader 10` in the running world and inspect the waterline frame by frame for flashes.
