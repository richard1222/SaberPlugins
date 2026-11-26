# SaberPlugins

SaberPlugins v1.00 - by Richard (Saber)

WHAT IT IS
SaberPlugins is a boot plugin manager for your PS3. On CFW, plugins (SPRX files) load automatically when the console boots - things like webMAN's FTP server or DS45Pad for DualShock 4 / DualSense support. Until now, turning one on or off meant editing boot_plugins.txt by hand over FTP and hoping you didn't typo a path. SaberPlugins shows every plugin on your console in one list, tells you which ones are actually on, and flips them with a button press.

WHAT IT DOES
- Scans your console for plugins: /dev_hdd0/plugins, /dev_hdd0/tmp, and game folders - each shown with its size and ON/OFF state read from your real boot config (boot_plugins.txt, plus the no-Cobra list where a plugin has one).
- Toggle a plugin ON or OFF with a button press; the change applies on your next reboot.
- Restore Backup brings back an earlier boot config if a change didn't do what you wanted.
- Game-menu SPRX files (like the Matrix menu in /dev_hdd0/tmp/Matrix) are labeled for what they are: they're loaded by their game's own loader, not at boot - the app tells you that instead of pretending a toggle would do something.
- Standing warnings where they matter: changes apply on reboot, and game menus won't load if syscalls are disabled.

WHY IT'S SAFE
Editing the boot config by hand is how consoles end up in boot loops, so SaberPlugins treats every change like it matters:
- Before ANY edit, it saves a verified backup of your current boot config in two places (the app's folder and /dev_hdd0/saberplugins-backups).
- Writes are atomic, then read back and compared byte-for-byte; if the read-back doesn't match, the previous config is restored automatically.
- A backup that fails verification is refused - it will never write a config it couldn't verify.
- It NEVER deletes a .sprx file. Toggling only edits the boot list; your plugin files stay exactly where they are.

Requirements: PS3 with CFW (Evilnat/Cobra) or HEN with a boot plugin config. Changes take effect on reboot.

## Build

PSL1GHT + SDL2:

    make pkg          # build the PKG (title ID SPLG00001)
    make host-test    # run the host tests

## Credits

by Richard (Saber)
