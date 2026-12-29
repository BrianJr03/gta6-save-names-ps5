# GTA VI Save Names for PS5

Give your manual GTA VI saves your own names in the game's Load menu, from a web page on your phone. Handy when some saves belong to
certain mods. It's a small payload for jailbroken PS5s, and you don't need a computer once it's in Payload Manager.

<img src="images/page.png" alt="The page, with three saves and a field to rename each one" width="300">

## Tested on

| | |
|---|---|
| Works | GTA VI 01.003.001 (`PPSA38500`, backup copy) on firmware 14.42 |
| Should work, not tried yet | `PPSA01547` and `PPSA29660`, other game versions and other jailbroken firmware |

If you try something from the second row, please open an issue and say how it went.

## Install

1. Download [gta6-save-names.elf](https://raw.githubusercontent.com/BrianJr03/gta6-save-names-ps5/main/download/gta6-save-names.elf) (version 1.0.0).
2. Upload it to [Payload Manager](https://github.com/itsPLK/ps5-payload-manager) and load it. A notification shows an address like
   `http://192.168.1.50:8097`.

Or add this source in Payload Manager (Settings > Manage Sources) and install it from there:
`https://raw.githubusercontent.com/BrianJr03/gta6-save-names-ps5/main/download/payloads.json`

## Rename a save

1. Close GTA VI completely.
2. Open the address on your phone or computer, in the same network as the PS5.
3. Type a name next to a save and press **Rename**. Up to 40 characters fit.
4. Start the game and open the Load menu.

**You saved over a renamed slot?** The game puts its mission name back. Close the game, open the page and press **Restore**.

**You want the game's name back?** Press **Use the game's name**. If the page doesn't know it, because another tool renamed the save,
save over that slot in the game.

## Good to know

- It changes only the PS5's own list of saves. It never opens the saves themselves.
- Before every change it copies that list to `/data/gta6-save-names/backups`. The newest 20 copies stay.
- It won't rename anything while GTA VI is open.
- Only the 15 manual slots can be renamed, not the autosave.
- The page has no password. Anyone in your home network can use it while it runs. **Stop** at the bottom of the page ends it, and your
  names stay.
- Back up your saves before you use any tool like this one.

## How it works

GTA VI builds its Load menu from the PS5's list of saves, `savedata.db`. Each entry has a name and a number that stands for the mission
and the percentage. With a number, the menu shows the mission and ignores the name. With the number 0, it shows the name. Save Names
writes your name and a 0, and keeps the game's own two values in `/data/gta6-save-names/names.db`.

## Build it

You need clang 18 and [ps5-payload-sdk](https://github.com/ps5-payload-dev/sdk) 0.50. For firmware 14.23 and newer, also install the `crt`
folder from the SDK's commit `ca939c8`.

    make PS5_PAYLOAD_SDK=/opt/ps5-payload-sdk
    make test && python3 test/test.py

The tests run the same code on a PC (Linux, gcc) with made-up saves.

## Credits

- [kerrdec97](https://github.com/kerrdec97/gta6-save-transfer) found that the Load menu reads `savedata.db`.
- [earthonion's Garlic SaveMgr](https://github.com/earthonion/garlic-savemgr) showed how to see which game is open.
- [ps5-payload-dev](https://github.com/ps5-payload-dev/sdk) makes the SDK. [SQLite](https://sqlite.org) is included, in the public domain.

Licence: [GPL-3.0 or later](LICENSE). Not connected to Rockstar Games or Sony.
