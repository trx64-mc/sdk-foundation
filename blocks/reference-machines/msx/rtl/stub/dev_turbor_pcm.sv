// SPDX-License-Identifier: GPL-3.0-or-later
// Stub of dev_turbor_pcm for the MSX core (docs/specs/msx-architecture.md 1.3, 2.2): same module name and ports as the instance at devices.sv:422
// (the original is not vendored: Q2: no turbo R PCM), outputs at the value a device that is not enabled leaves on its bus.
// mute_all 0: devices.sv `mute(turbor_mute || machine_pause)`.
module dev_turbor_pcm (
    cpu_bus_if.device_mp     cpu_bus,
    input  MSX::io_device_t  io_device[3],
    output             [7:0] data,
    output MSX::sound_t      sound,
    output                   mute_all
);
    assign data     = 8'hFF;
    assign sound    = '0;
    assign mute_all = 1'b0;
endmodule
