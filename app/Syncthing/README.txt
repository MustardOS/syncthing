Syncthing for MustardOS

Open Syncthing from Applications. Select Download Syncthing to fetch the latest official release
from GitHub, then turn Syncthing on. Update Syncthing checks for a newer release at any time.

When it is on, it starts with the device, asks Syncthing to rescan when content closes or the
network connects, and waits briefly for changes to finish syncing before the device sleeps or shuts
down. Each of these can be turned off in the application.

Set it up in a browser at http://<device address>:7070, then pair it with your own Syncthing
devices and share the folders you want, such as /mnt/mmc/MUOS/save. The web port can be changed in
the application.

Its settings are kept in MUOS/syncthing on your storage, the same place earlier MustardOS releases
used, so an existing setup carries over.

Turning it on also turns on User Hook Scripts in Advanced settings, which it needs to run at those
moments. Its hook scripts are named syncthing.sh inside MUOS/hook.
