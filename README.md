# OpenBLOPS-NX with Animated Camos

OpenBLOPS-NX is a source reconstruction of **Black Ops** for Windows PC and Nintendo Switch. Campaign, Multiplayer, and Zombies are playable, including the base-game and DLC Zombies maps.

The port was made primarily by [HDErick](https://github.com/HDErick) and [NaGaa95](https://github.com/NaGaa95/), then later improved by Voyd, [Bap](https://github.com/Geekmaxxer) and [Joolace](https://github.com/Joolace).

- **Campaign** uses the single-player build and supports saving and resuming at checkpoints.
- **Multiplayer** uses a separate build. Direct-connect builds include a community server browser, public and password-protected hosting, and offline matches with bots.
- **Zombies** runs from the single-player build. It supports solo play and online co-op in direct-connect builds with Zombies networking.
- **Local split-screen** is experimental.

You need your own copy of the PC game and the DLC files for any DLC you want to play. This repository contains source code and tools. Game data comes from your installation.

## Animated Camos

This fork brings Animated Camos to Nintendo Switch and Switch 2 through changes to the engine and fastfile converter. The PC mod repository holds the asset source. The Switch layout ZIPs carry the converted map patches and shared `iw_animatedcamos.iwd`. [T5-Animated-Camos](https://github.com/Geekmaxxer/T5-Animated-Camos) · [Switch installation guide](README-SWITCH.md#installing)

### Custom weapons

- Karambit
- Sliquifier

### Animated weapons and equipment

- **Original pack** includes AK-74u, AUG, Ballistic Knife, 31-79 JGb215 (Baby Gun), Bouncing Betty, Bowie Knife, China Lake, Claymore, Crossbow, Commando, CZ-75, Dragunov, FAL, FAMAS, G11, Galil, Gersch Device, HK21, HS10, L96A1, M72 LAW, M14, M16, M1911, Monkey Bombs, MP5, MP40, Olympia, Python, Ray Gun, RPK, Scavenger, Sliquifier, SPAS, Spectre, Stakeout, STG-44, Thundergun, Thompson, Wunderwaffe, Wave Gun, and both Zap Guns.
- **Added in the PC fork** were PM63, Freeze Gun, Death Machine, Arisaka, BAR, Double Barrel (long and sawed-off), FG42, Gewehr 43, Kar98k (including scoped), M1 Carbine, M1 Garand, Trench Gun, Type 100, Sickle, Bowie and Sickle combinations with the Ballistic Knife, Frag Grenade, Stielhandgranate, Semtex, QED, Matryoshka Dolls, and Spikemore.
- Pack-a-Punch variants, models shown on purchased wall buys, and third-person models of held weapons also use animated materials.

### Extra features

- Normal or Goth Misty for the Zombies roster, or stock characters with animated hands and gloves. Goth uses skull-pattern sleeves and gloves in first person and base Misty in third person. Both Misty layouts use static arms and hands.
- Living zombies with cycling RGB eyes, animated Mystery Box casings and trap switches, and animation on George Romero's camera light pole and sunglass frames.
- Animated Claymores, Spikemores, and Bouncing Bettys after placement. The English main menu TVs share the M14's animated lightning camo.
- Custom effects, the animated Earth, and the removal of the Thundergun's color overlay from Fraga's extras.

### Switch port changes

- The updated converter handles mod fastfile asset references, menus, and external textures. The engine loads the converted per-map patches and selects stock or animated variants for the five texture switches.
- Native Field of View (55–130) and FOV Scale (0.8–2.0) sliders live in **Options > Game** alongside the five Animated Camos texture toggles (removing the original stock FOV entry from **Options > Graphics**) and preserve the selected FOV through scripted transitions.
- Automatic **Mod Launcher (`MODS`) coexistence** on OpenBLOPS-NX 1.2.0: whenever a Zombies mod or custom map modifies textures, materials, weapons, or any of the 10 stock maps, Animated Camos automatically disables itself (falling back to stock patches and excluding `iw_animatedcamos.iwd`) and re-enables cleanly when switching back to Unmodded Black Ops.
- The port restores water rendering, animates trap switch housings as well as levers, and uses OpenBLOPS-NX 1.2.0's expanded FX pool, Dead Ops Arcade support, and Mesa 26.3.1 / DXVK Sarek 1.14.1 renderer.

## Source and setup

- **Windows PC.** With Visual Studio 2022, CMake, and the June 2010 DirectX SDK, run `./tools/pc/build.ps1 -GameFolder "C:/path/to/GAMEFOLDER"` in PowerShell. It builds `OpenBLOPS.exe` (Campaign and Zombies) and `OpenBLOPS-MP.exe` (Multiplayer) in `build-nx/PC-build/`.
- **Nintendo Switch and Switch 2.** The [Switch guide](README-SWITCH.md) covers installing the base game, applying Animated Camos, and building the executables.

Online server discovery and public listings require a community directory endpoint: set `bo1_directory` to its `IPv4:port` (see [Switch notes](README-SWITCH.md#settings)). Direct-IP and offline play are also available.

## Credits

- **Multiplayer implementation** came from SwagSoftware.
- **Initial base-game Zombies implementation** by [femboyvalve](https://github.com/femboyvalve).
- **Zombies DLC and the full single-player Campaign implementation** by [NaGaa95](https://github.com/NaGaa95/), who also contributed the original devkitPro scaffolding and mesa-switch work.
- **Installer idea and compression techniques** by [Chansey](https://github.com/ChanseyIsTheBest), [xsaja](https://github.com/xsaja) and [StevensND](https://github.com/StevensND).
- **Server design and online functionality** by [ToeKnee](https://github.com/tonytrawl).
- **Animated Camos** by BoneCrusher, enhanced and ported by [Geekmaxxer](https://github.com/Geekmaxxer), with extras from Fraga. Thanks to TC for animated camos, Badger for the animated Betty, and Clippy95 for the Misty model.

## Other relevant projects

- [Black Ops 2 Requiem Project](https://github.com/HDErick/BO2-Requiem-NX)

Licensed under [GPL-3.0](LICENSE).
