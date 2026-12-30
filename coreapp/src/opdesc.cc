// T389 D3: one line for every operation the base registers. A new add_op in coreapp/src needs its line here (tests/coreapp/test_lists389.cc).
#include "opdesc.h"
#include "mediarec.h"
#include "picture.h"
#include "home.h"
#include "power.h"

#define INTERNAL(op) { op, 0, 0, 0, 0, OD_INTERNAL }

static const OpDesc g_ops[] = {
    // ---- the machine and the board
    { "machine.warm_reset", "Reset", "Resets the machine; what is in memory stays where the machine can do that.", "/reset", 0, 0 },
    { "machine.cold_reset", "Cold reset", "Resets the machine as if it had just been switched on.", "/coldreset", 0, 0 },
    { "machine.restart", "Restart core", "Starts the core again from the beginning.", "/restart", 0, 0 },
    { "machine.reload_roms", "Load the ROMs again", "Reads the ROM files again and starts the machine with them.", "/roms", 0, 0 },
    { "machine.read_mem", "Read memory", "Reads bytes of the machine's memory from an address on.", "/peek", 0, 0 },
    { "machine.write_mem", "Write memory", "Writes bytes, given as hex digits, into the machine's memory.", "/poke", 0, 0 },
    INTERNAL("machine.put_builtin_rom"),
    INTERNAL("romset.put"),
    { POWER_OP_CYCLE, "Power cycle", "Switches the board off and on again.", "/powercycle", 0, 0 },
    { POWER_OP_OFF, "Power off", "Switches the board off.", "/poweroff", 0, 0 },
    { "machine.to_host", "Back to the host", "Writes changed media back and returns to the host's menu.", "/host", 0, 0 },
    { "tour.start", "Menu tour", "Plays the core's tour at the board.", "/tour", 0, 0 },
    { "app.open", "Open an application", "Opens an application of the core by its name, with an action and a file if it takes them.", "/app", 2, 0 },

    // ---- the floppy drive's library (cbm1541.cc)
    { "drive.mount", "Mount in the drive", "Puts a disk image into the drive.", "/drivemount", 0, 0 },
    { "drive.eject", "Eject from the drive", "Takes the disk out of the drive.", "/driveeject", 0, 0 },
    { "drive.save", "Save the disk", "Writes the disk in the drive into a file.", "/drivesave", 0, 0 },
    { "drive.create", "New disk in the drive", "Makes a new disk image and puts it into the drive.", "/drivenew", 0, 0 },
    { "drive.reset", "Reset the drive", "Resets the drive.", "/drivereset", 0, 0 },
    { "drive.set_rom", "Drive ROM", "Loads the drive's ROM from a file.", 0, 0, 0 },
    { "drive.mount_run", "Mount and run", "Puts a disk into the drive and starts it.", 0, 0, 0 },
    { "drive.mount_run_file", "Mount and run a file", "Puts a disk into the drive and starts one file of it.", 0, 0, 0 },
    { "drive.set_power", "Drive on or off", "Switches the drive on or off.", 0, 0, 0 },
    { "drive.set_bus_id", "Drive number", "Sets the number of the drive on the bus.", 0, 0, 0 },
    { "drive.set_model", "Drive model", "Sets which drive it is.", 0, 0, 0 },
    { "drive.set_ram", "Drive memory expansion", "Switches the drive's extra memory on or off.", 0, 0, 0 },
    { "drive.set_swap_delay", "Disk change delay", "How long the drive sees no disk at a change.", 0, 0, 0 },
    INTERNAL("drive.poll"),
    INTERNAL("drive.resync"),
    INTERNAL("drive.put_rom"),
    INTERNAL("drive.put_rom1581"),
    INTERNAL("drive.put_rom1571"),

    // ---- media
    { "window.mount", "Mount a disk", "Puts a disk image into a floppy drive; without a number into the first.", "/mount", 1, 0 },
    { "window.eject", "Eject a disk", "Takes the disk out of a floppy drive; without a number out of the first.", "/eject", 1, 0 },
    { "sectors.mount", "Mount a hard disk", "Connects a hard disk image; without a number as the first unit.", "/mounthd", 1, 0 },
    { "sectors.eject", "Eject a hard disk", "Disconnects a hard disk; without a number the first unit.", "/ejecthd", 1, 0 },
    { "sectors.mount_folder", "Mount a folder as a hard disk", "Connects a folder as a hard disk; the path ends in the size in GB: /SD/games/1.", "/mountdir", 1, 0 },
    { "disk.create", "New disk", "Makes a new, empty disk image; without a name it is named like its file.", "/newdisk", 1, 0 },
    { "writeback.flush", "Write back now", "Writes a changed cartridge back to its file now.", "/flush", 0, 0 },
    INTERNAL("writeback.mode"),
    INTERNAL("writeback.poll"),
    INTERNAL("writeback.open"),
    INTERNAL("writeback.answer"),
    INTERNAL("writeback.leave"),
    INTERNAL("media.poll"),
    INTERNAL("media.flush_for_core"),
    INTERNAL(PERSIST_OP),

    // ---- configs and settings
    { "config.save", "Save a config", "Saves the settings and the mounted media under a name.", "/saveconfig", 0, 0 },
    { "config.load", "Load a config", "Takes the settings and the media of a saved config and resets the machine.", "/loadconfig", 0, 0 },
    INTERNAL(CONFIG_JOB_OP),
    { "settings.set", "Change a setting", "Gives a setting a new value.", "/set", 0, 0 },
    { "settings.get", "Show a setting", "Says the value of a setting.", "/get", 0, 0 },
    { "settings.save", "Save the settings", "Writes the settings to the core's file.", "/save", 0, 0 },
    { "settings.discard", "Discard the changes", "Drops what was changed since the settings were saved.", "/discard", 0, 0 },
    { "settings.load_file", "Load settings from a file", "Takes the settings a .cfg file names.", "/loadsettings", 0, 0 },
    { "settings.reset_to_host", "Reset the settings", "Deletes the core's own settings; the host's values and the defaults are in force again.", "/defaults", 0, 0 },
    INTERNAL("settings.reset_defaults"),            // the same as reset_to_host, each with the menu's own question
    INTERNAL("settings.clear"),
    INTERNAL("settings.noop"),
    INTERNAL("settings.load_staged"),
    INTERNAL("settings.autosave"),
    INTERNAL(PICTURE_OP),
    INTERNAL(SCALE_OP),
    INTERNAL(SMOOTH_OP),
    INTERNAL(FOLLOW_OP),
    INTERNAL(ANALOG_OP),
    INTERNAL(AVCOL_OP),
    INTERNAL("volume.apply"),
    { "volume.change", "Louder or softer", "Changes the volume by up to two steps, up or down.", "/volume", 0, 0 },
    INTERNAL("tone.apply"),
    INTERNAL("hotkeys.apply"),
    INTERNAL(HOME_OP),
    INTERNAL("base.joystick"),
    INTERNAL("base.mouse_mode"),
    INTERNAL("base.mouse_sens"),
    INTERNAL("base.mouse_accel"),
    INTERNAL("base.wheel_sens"),
    INTERNAL("base.wheel_dir"),
    INTERNAL("led.load"),
    INTERNAL("mouse.sens"),
    INTERNAL("mouse.accel"),
    INTERNAL("mouse.mode"),
    INTERNAL("pad.set_map"),
    INTERNAL("pad.port"),
    INTERNAL("pad.poll"),
    INTERNAL("pad.map.begin"),
    INTERNAL("pad.map.next"),
    INTERNAL("pad.map.back"),
    INTERNAL("pad.map.cancel"),
    INTERNAL("pad.map.tick"),
    INTERNAL("menu.pad_map_1"),
    INTERNAL("menu.pad_map_2"),
    INTERNAL("menu.pad_map_port"),

    // ---- files
    { "files.copy", "Copy", "Copies a file or a folder.", "!copy", 0, OD_JOB },
    { "files.move", "Move", "Moves a file or a folder.", "!move", 0, OD_JOB },
    { "files.delete", "Delete", "Deletes a file, or a folder with everything in it.", "!delete", 0, OD_JOB },
    { "files.rename", "Rename", "Gives a file or a folder a new name.", "!rename", 0, 0 },
    { "files.mkdir", "New folder", "Makes a new folder: a name in the folder of the menu, or a whole path.", "!mkdir", 0, 0 },
    { "files.set_home", "Set the home folder", "Makes a folder the home folder; without a path the one the Library is on.", "!home", 1, 0 },
    INTERNAL("files.step"),
    INTERNAL("files.copy_job"),
    INTERNAL("files.move_job"),
    INTERNAL("files.delete_job"),
    INTERNAL("files.paste_job"),
    INTERNAL("files.clip"),
    INTERNAL("files.nop"),
    INTERNAL("files.mark_all"),
    INTERNAL("files.mark_none"),
    INTERNAL("lib.show"),
    INTERNAL("menu.t64"),
    INTERNAL("menu.browse"),
    { "menu.screen", "Show a menu page", "Opens the menu at the board on a page, named like F3/library.", "/menu", 1, 0 },

    // ---- network and diagnostics
    { "wifi.toggle", "WiFi on or off", "Switches WiFi on when it is off, and off when it is on.", "/wifi", 0, 0 },
    { "stream.start", "Start a stream", "Sends a stream to the address in the settings: 0 video, 1 audio, 2 debug.", "/stream", 1, 0 },
    { "stream.stop", "Stop a stream", "Stops a stream: 0 video, 1 audio, 2 debug.", "/streamstop", 1, 0 },
    { "stream.start_to", "Start a stream to an address", "Sends a stream to host:port, for a number of ticks or until it is stopped.", "/streamto", 2, 0 },
    INTERNAL("net.fx"),
    { "diag.bug_report", "Bug report", "Writes a bug report to the medium.", "/report", 0, 0 },
    { "diag.save_log", "Save the debug log", "Writes the debug log to a file.", "/savelog", 0, 0 },
    { "diag.clear_log", "Clear the debug log", "Empties the debug log.", "/clearlog", 0, 0 },
    { "diag.save_edid", "Save the EDID", "Writes what the screen says about itself to a file.", "/saveedid", 0, 0 },
    INTERNAL("diag.nop"),
};

void core_describe()
{
    svc_describe(g_ops, (int)(sizeof(g_ops) / sizeof(g_ops[0])));
    svc_lists(core_lists, core_nlists);
}
