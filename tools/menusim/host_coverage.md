# Host A/B coverage (T239.6 D17)

What `tools/menusim/same_host.sh` plays of the host application and what it does not reach. The screens and states are the rows of the
host inventory (section 2 of the T239.6 inventory of 2026-12-16: frame, pages, flows). A run is named `file:run`; every run is played in
480p, 720p and 1080p (`--all-modes`: also 576p, 720p60, 1080p60). The step that shows the state is named where it is not the run's last
key. "Checked" = the run was played on the golden tree (integration f705946fd) and its UI-service snapshot shows the screen (screen,
modal title, status text); the pictures were looked at for the rows marked (P).

## How a run is played

- `run.sh --host --steps FILE [--shots DIR]` (hostsim.cc, "the A/B steps"): the frame as the display holds it and the UI service's
  snapshot (`hostapi_render`, the JSON `/v1/ui/state` answers) after the start, after every key, at every key a page takes inside a key
  (`q`), after `WAIT:ms` (`time`), at a page that waits for nothing (`wait`), and drawn whole at the end (`redraw`).
- Keys reach the host as the board's main loop hands them over: to the screen, or into the keyboard queue while a job (a flow, the rename
  field, the WiFi modals) runs; the job is stepped in 20 ms passes until it waits for the person.
- Determinism: every tree of `mktree.py` gets one file time (2026-10-30 14:00 UTC) and boot.cfg's stored mtimes are set to it
  (`MENUSIM_FIXED_TIME`), both trees run over the same path (`MENUSIM_HOST_DIR`), free space is the rig's 15 GB (`g_fake_free`), the
  clock is the bench's (it moves only by the host's waits, the passes and `WAIT`).
- Contract for a rebuilt host (what hostsim.cc calls): `hostui_test_init`, `hostui_test_key`, `hostui_test_pump`, `hostui_test_mode`,
  `hostui_test_video`, `hostui_test_dump`, `hostui_test_api_init`, `hostui_test_api_pass`, `hostui_test_ui_task`, `hostui_test_job_async`,
  `hostui_test_job_active`, `hostui_test_job_state` (values of `HcJobState`), `hostui_test_job_step`, `hostapi_render`, and the tree's own
  `tests/hostapp/host_rig.h`, `render/stub`, `render/mktree.py`, `srclist.sh` (which may set `HOSTSIM_UI_SRCS`, the sources of its screens).

## Frame and common elements

| # | Screen / state | Run(s) | Checked |
|---|---|---|---|
| 1 | Top bar: TRX64, host, chips (app, host, SD, USB, LAN address) | every run, step 000 | yes (P) |
| 2 | Navigation rail, the current view marked (F1 Boot menu, F3 File Browser, F5 Download, F7 Edit menu, F8 System; T328 D1) | menu:menu_start, browse:browse_media, edit:download_page, edit:edit_start, misc:net_page, settings:set_rows | yes (P) |
| 3 | Foot (key bar); two lines in the compact layout | every run; 480p | yes |
| 4 | Views: menu, browse, edit, net, settings, colours | as 2, misc:colours | yes |
| 5 | Selection mark, last row selected | menu:menu_last_row, edit:edit_last_row, browse:browse_pages, settings:set_rows | yes |
| 6 | Note line of each view (menu, browse, edit, settings) | menu:menu_recheck, browse:delete_file, edit:edit_rename_cancel, settings:set_report | yes |
| 7 | Title and sub line, the key sentences of the sub lines | every view | yes |
| 8 | Foot texts of every context (menu, configs, browse, pick, inspect, replace question, edit, settings, power question, WiFi, picture page, cores, cores questions, colours, wizard) | the runs of rows 9-37 | yes |

## Pages, panels, flows

| # | Screen / state | Run(s) | Checked |
|---|---|---|---|
| 9 | F1 boot menu: title, sub, position "a-b of n", paging (+ - PGDN PGUP) | menu:menu_start, menu_page_keys, menu_last_row | yes |
| 10 | F1 empty: the "No cores yet" hint | menu:menu_empty (tree cm30) | yes |
| 11 | F1 logo row: 32x32 icon, text tile ("Core", short names PET / MMMM / letters), version column, P badge, L badge (large core), auto badge, configs badge | menu:menu_start; browse:add_tiles, add_logos, add_large; menu:cfg_page | yes (P for menu_start) |
| 12 | F1 pictograms: green (hash ok), red (contract 3, missing, bad icon) | menu:menu_start, menu_last_row; browse:add_refused | yes |
| 13 | F1 status line: state word, "RETURN starts with: <config>", messages (refused, re-check) | menu:menu_start_refused, menu_recheck, cfg_auto | yes |
| 14 | Config overlay: rows, paging, auto, delete (DEL twice), rename, safe-mode row, "Start with default settings" of a stock firmware, patch rows | menu:cfg_page, cfg_auto, cfg_delete, cfg_rename_safe_row, stock_overlay, firmware_patches; browse:configs_file | yes |
| 15 | Rename panel (config, menu entry): typing, cursor keys, empty name, cancel, a name longer than the field | menu:cfg_rename, cfg_rename_cancel, cfg_rename_empty; edit:edit_rename, edit_rename_cancel, edit_rename_empty, edit_rename_long | yes |
| 16 | F7 edit menu: move (+ = -), auto, remove (DEL twice, cancel), default config LEFT/RIGHT, paging, a stock firmware's entry | edit:edit_move, edit_default, edit_remove, edit_remove_cancel, edit_defcfg, edit_paging, edit_stock | yes |
| 17 | F3 media level, folders, files, '..', right panel (manifest lines, size of an 8.3 GiB file, not a bundle), long names, three pages of rows | browse:browse_media, browse_flash, browse_sd, browse_usb_folders, browse_cores, browse_images, browse_old, browse_pages, browse_long_name, browse_sized, browse_logos | yes |
| 18 | F3 empty folder "(empty)" | browse:browse_empty_folder (tree wiz) | yes |
| 19 | F3 add (A): added, added again, refused (contract, host, not a bundle), a folder | browse:add_tiles, add_again, add_refused, add_folder_refused, add_logos, add_large | yes |
| 20 | F3 start (S), configs (RIGHT) of a file | browse:start_file, start_file_refused, configs_file | yes |
| 21 | F3 delete: file, cancel, non-empty folder, '..', a medium | browse:delete_file, delete_cancel, delete_folder_full, delete_dotdot, delete_media | yes |
| 22 | F3 copy / move: the target pick, copied (read back), the same file, the replace question yes / no, pick cancelled, a folder refused | browse:copy_file, copy_same_file, copy_replace_yes, copy_replace_no, copy_pick_cancel, move_file, move_folder, copy_folder_refused | yes |
| 23 | F3 keys on the media level (A S C M P R U Z RIGHT) | browse:keys_on_media | yes |
| 24 | F8 tab 2 Network: the Ethernet, FTP and WiFi data boxes above the rows (F7 showed them before T328) | misc:net_page, settings:set_tab2 | to check |
| 24a | F5 Download (T328 UI-2) over the dl tree: the list (columns Name, Version, Registry, the marks; the host row first, set apart), install (RETURN, I), download (D), the bar and its cancel (<-), remove (DEL: no, yes), update all (U: no, yes, the summary), the host row, the refusal box (each failing check), the empty registry, no index | edit:download_page, download_back, dl_list, dl_install, dl_install_i, dl_download, dl_cancel (q step: <-), dl_remove_no, dl_remove, dl_update_all_no, dl_update_all, dl_host, dl_refusal, dl_refusal_net, dl_empty, dl_noindex | to check |
| 24b | F8 System: the four tabs, the digits 1-4, the last tab per run | settings:set_tab2, set_tab3, set_tab4, set_tab_digits, set_tab_left | to check |
| 24c | F8 tab 3 Flash Health & Maintenance (T327 S7): the map and the numbers, tidy and fragmented, the D6 note, Application slot, Backup while compacting, Free lost clusters, Compact (no, yes, with the medium), Delete the core copy | settings:set_tab3, set_tab3_frag, set_appslot, set_fhbackup, set_freelost, set_compact_no, set_compact, set_compact_medium, set_delcopy | to check |
| 24d | F8 tab 4 Registries (T328 D14, D16): Show test entries, the sources (official first, DEL refused), add by URL (added, refused, ESC), remove (no, yes; F5 then shows no source) | settings:set_tab4, set_tab4_dl, set_showtest, set_reg_add, set_reg_add_bad, set_reg_add_esc, set_reg_del_official, set_reg_del_no, set_reg_del | to check |
| 25 | Colour test (key C of F8 tab 1): patterns, single / multi buffer, report, close | misc:colours, colours_esc | to check |
| 26 | F8 settings: every row of the tabs, its help text, every value of Boot behaviour, Core program, Analogue out, A/V colour, Joystick in menus, Protect, FTP, Application slot, Backup while compacting, Show test entries | settings:set_rows, set_tab2, set_tab3, set_boot, set_coreapp, set_analogue, set_avcol, set_joystick, set_protect, set_ftp, set_appslot, set_fhbackup, set_showtest | to check |
| 27 | Picture: next mode from F8, the picture question (keep, revert, ESC, countdown run out), the V key | settings:set_picture_keep, set_picture_revert, set_picture_esc, set_picture_countdown, set_v_key | to check |
| 28 | Picture page: rows, apply, question | settings:set_picture_page, set_picture_page_revert | to check |
| 29 | Format flash drive / power cycle / power off question: no, other key, yes; the letters P and O (T328 D5) | settings:format_no, power_cycle_no, power_cycle_other, power_cycle_yes, power_off_no, power_off_yes, power_cycle_letter_no, power_cycle_letter_yes, power_off_letter_no, power_off_letter_yes | to check |
| 30 | Bug report (RETURN and the letter B) | settings:set_report, report_letter | to check |
| 31 | Cores and ROMs: list, paging, 30 cores, a folder too big for the page, the two questions (Y, RETURN, other key), delete | settings:set_cores, set_cores_left, set_cores_30, set_cores_big, cores_delete_yes, cores_delete_no1, cores_delete_no2, cores_delete_move, cores_scan_stop | to check |
| 32 | WiFi page: rows, values, static fields, scan (the stub's empty list), manual entry, last, disconnect, forget (F twice) | settings:wifi_page, wifi_values, wifi_static_ip, wifi_scan, wifi_manual, wifi_manual_cancel, wifi_last, wifi_disconnect, wifi_forget | to check |
| 32a | Ethernet page (T328 D13): Status, address and MAC rows, Use DHCP and the four static rows dimmed while DHCP is on, a typed address, the note of RETURN on a static row with DHCP on, ESC back to tab 2 | settings:eth_page, eth_dhcp, eth_static_ip, eth_static_ip_cancel, eth_dhcp_on_explains | to check |
| 33 | Inspect for ESP32: F3 in inspect mode, each file of the _txu tree's esp folder | settings:set_inspect, set_inspect_files, inspect_1 .. inspect_5 | to check |
| 34 | Format: Flash refused, ask page, wrong name, cancel, the second RETURN too early, the countdown run out, the format with its result page | flows:format_flash_refused, format_sd_ask, format_typo, format_repeat_return, format_countdown_over, format_run (q step: result page) | yes |
| 35 | Restore (R) of every file of the _fwr tree: the refusal pages | flows:restore_rows, restore_1 .. restore_7 | yes |
| 36 | Convert (P) of every file of the _cv tree, on the stick and on the Flash: packaged, refused, not a firmware | flows:convert_rows, convert_cfw, convert_junk, convert_txt, convert_cor, convert_ue2, convert_flash | yes |
| 37 | .txu update (U) of every file of the _txu tree: the check pages, the questions | flows:update_rows, update_1 .. update_11 | yes |
| 38 | Patches: the inbox, register (A) with its replace question, make a patch (P) with its field entries, cancel, without a card | flows:patch_inbox, patch_register, patch_register_2, patch_register_replace, patch_make, patch_make_cancel, patch_keys_fw, patch_nosd | yes |
| 39 | Start panel: step, bar, stop hint, the error; started from F1, from F3, a config, a stock firmware's defaults; "Take over settings from ..." with no source (T382; the list and the question need the flash store: `emu_host040.py --only=take`) | menu:menu_start_entry, menu_configs_start, cfg_start, stock_start_defaults, stock_take_none; browse:start_file (each a q step) | yes (P) |
| 40 | Start question of a foreign firmware: up, yes, no; with its patch; the ESP32 module too old or not answering; without a card | menu:firmware_start_ask, firmware_start_yes, firmware_start_no, firmware_patch_start, firmware_patch_esp_old, firmware_no_esp, firmware_nosd | yes |
| 41 | Setup wizard (new installation) and update flow: every page, back, ESC, the picture page (EDID with 60 Hz only, with 50 Hz), new installation without folders, missing ROM files, from F8 | misc:wiz_new, wiz_new_back, wiz_new_esc, wiz_new_edid60, wiz_new_edid50, wiz_wiznew, wiz_wizvc, wiz_rows, wiz_update, wiz_update_esc, wiz_from_settings; settings:set_setup | to check |
| 42 | Coach (tour steps of the wizard) | misc:wiz_wiznew, wiz_new | to check |
| 43 | Search overlay (C= SPACE) in menu, browse, edit, settings, network (F8 tab 2), Cores and ROMs, WiFi; not over the config overlay | misc:find_menu, find_menu_esc, find_browse, find_edit, find_settings, find_net, find_cores, find_wifi, find_none_in_overlay | to check |

## Not reached by the simulator, and why

| Screen / state | Why |
|---|---|
| Unzip flow and its one-file picker (Z on a .zip) | No tree of `mktree.py` has a .zip; Z on another file is played (browse:unzip_not_zip). The flow's screens are for the ue2emu stage. |
| Recovery guard / repair flow (T265) | hostsim's `guard_info()` reports a start by something else (no guard block from the boot ROM): the flow never opens. |
| The writing pages of restore, .txu update and ESP32 flashing (erase, program, verify, result) | The simulator has no flash chip: the flows stop at "This board: none" / the refusal page. ue2emu stage. |
| Direct start text ("Starting <name> - hold C= for the menu") | Drawn on the hardware text layer (app/video/ovtext.cc, SDK base), not into the LVGL frame, and only by the power-on direct phase, which `hostui_test_init` does not run. |
| Splash and the saved menu picture at power-on | Power-on path (`startup`), not run by `hostui_test_init`. |
| A running flow cancelled with ESC in the middle (format, copy of a big file) | Keys reach a job only when it waits for the person; the copy of the 8.3 GiB file would write 8.3 GiB to the Mac's disk and is not played. |
| Copy / move progress notes ("Copying x: 37%    <- cancels") | The files of the trees copy in one pass; no note is drawn between two steps. |
| Yellow pictogram (an entry whose stored check differs from its file) | No tree has such an entry after the fixed file times; not played. |
| WiFi pick list with networks | The stub's scan has no networks (`g_naps` 0); the empty list is played. |
| Toast of the UI service (event stream) | The snapshot holds no events; the note line it mirrors is compared. |
| F5 home-medium question (an empty boot menu, T239.4.2 S16) and Menu full (32/32) | No tree of `mktree.py` has an empty or a full boot.cfg next to the registries; the render bench builds both (`T239.4.2 S16`, `S13`). |
| A compaction cancelled with <- in the middle | As the flows above: keys reach a job only when it waits; the rig's compaction has no step that waits. |

Count: 48 rows reached (43 numbered, 24a-24d and 32a) of 60 screens and states (48 + the 12 above).
