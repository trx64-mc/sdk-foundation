# Timing constraints of the SD card pins for sd-fast (sd_phy.vhd: the four pin flops sit in the IOBs by the IOB attribute in the VHDL,
# OLOGIC on SSn, SCK and MOSI, ILOGIC on MISO). The package pins are not here: they are in the core's pins.xdc, as for sd-slow.
# Read this file after the core's clock constraints and in every core that takes sd-fast; a core that takes sd-slow does not read it.
# A line that is not applied is a defect, not a choice: after synthesis `report_timing -from [get_ports SD_MISO]` must show a slack
# that is a number (not `inf`) and `report_exceptions` must list the two multicycle paths below. XDC takes no `if`.
#
# The card (default speed, SD Physical Layer 6.7) changes MISO up to 14 ns after the falling edge of SCK, 0 ns at the least, and wants MOSI
# 6 ns before and 0 ns after the rising edge. The flop that takes MISO in sits SMP + 2 clocks (25 MHz) after the edge that launched the falling
# edge. The constraints check SMP 1 (3 clocks), the one sample point that works for every card: setup for a card of 14 ns, hold for a card of 0 ns.
# SMP 0 (2 clocks) fails setup for a card slower than about 12 ns, SMP 2 (4 clocks) fails hold by 0.3 ns for a card with no delay on a board with
# no delay (fast corner); the driver tests them with a CRC16-checked read and takes the middle of the working ones.
# MISO: the tool takes an input delay from the clock at the MMCM output (not at the flop). Time of SCK at the pad after that point, from the
# routed host's reports: the clock from the MMCM output to the flop 3.43 ns (BUFG and tree, slow corner) + clock to out 0.472 + OBUF 3.553 = 7.46 ns;
# plus the card's 14 ns and 2 ns of board and socket (both ways) = 23.5 ns. The least (fast corner): 0.613 + 0.177 + 1.254 = 2.04 ns, card 0 ns, board 0 ns.
# MOSI and SSn: the card's 6 ns of setup to the rising edge, which comes 2 clocks after they are launched; the tool does not count the launching
# flop's clock insertion at the card side, so its slack is the real one minus about 3.4 ns.
# The clock is the one the MISO flop runs on (the cpu clock of ultimate_sys), found from the flop, so no MMCM name is assumed.
set sd_clk [get_clocks -of_objects [get_pins -hierarchical -filter {NAME =~ *i_sd/*/miso_i_reg/C}]]
set_input_delay -clock $sd_clk -max 23.5 [get_ports SD_MISO]
set_input_delay -clock $sd_clk -min 2.0 [get_ports SD_MISO]
set_multicycle_path -setup 3 -from [get_ports SD_MISO] -to [get_cells -hier -filter {NAME =~ *i_sd/*/miso_i_reg}]
# Hold 3, not the usual N-1 = 2, and the reason is the report, not habit: the routed host (`report_timing -hold` on the checkpoint) gives hold slack +9.700 ns
# with -hold 3, -0.300 ns with -hold 2, -10.300 with 1. N-1 is right for data that changes every clock. MISO changes once per SCK period (the card changes it on
# the falling edge only), and the engine runs at 2 clocks per half period at the fastest (SPEED >= 1): 4 clocks. The capture before the one the setup check names
# is therefore 4 clocks earlier, setup edge 3 - 4 = launch edge -1, which is -hold 3 (hold = period in clocks - 1). Not valid for SPEED 0 (50 MHz, byte mode only:
# the engine refuses it) and not for a card that changes MISO at the rising edge (none does in SPI mode).
set_multicycle_path -hold 3 -from [get_ports SD_MISO] -to [get_cells -hier -filter {NAME =~ *i_sd/*/miso_i_reg}]
set_output_delay -clock $sd_clk -max 6.0 [get_ports {SD_MOSI SD_SSn}]
set_output_delay -clock $sd_clk -min 0.0 [get_ports {SD_MOSI SD_SSn}]
set_multicycle_path -setup 2 -to [get_ports {SD_MOSI SD_SSn}]
set_multicycle_path -hold 1 -to [get_ports {SD_MOSI SD_SSn}]
