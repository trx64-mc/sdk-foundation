// SPDX-License-Identifier: GPL-3.0-or-later
// Stub of dev_turbor_pause for the MSX core (docs/specs/msx-architecture.md 1.3, 2.2): same module name and ports as the instance at devices.sv:429
// (the original is not vendored: Q2: no turbo R pause device), outputs at the value a device that is not enabled leaves on its bus.
// hw_pause, pause_led, turbo_led 0: devices.sv ORs them into pause, pause_led and turbor_turbo_led.
module dev_turbor_pause (
    cpu_bus_if.device_mp     cpu_bus,
    input  MSX::io_device_t  io_device[3],
    input                    pause_key,
    output             [7:0] data,
    output                   hw_pause,
    output                   pause_led,
    output                   turbo_led
);
    assign data      = 8'hFF;
    assign hw_pause  = 1'b0;
    assign pause_led = 1'b0;
    assign turbo_led = 1'b0;
endmodule
