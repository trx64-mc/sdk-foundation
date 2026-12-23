# The VHDL of the host build: Gideon's RISC-V and the blocks around it (vendor/gideon), our
# boot ROM package for his bootrom_8k, and ultimate_sys.vhd that puts them together. Sourced by
# build.tcl; the GHDL benches (sim/eth, input, usb, ultsys) read the list from here.
set g ../vendor/gideon/fpga
# The SD card port: ultimate_sys.vhd instantiates `sd_port`, which is the block sd-fast (sd_phy, sd_stream, sd_port) or the block sd-slow (sd_port alone).
# The files the core holds say which one it took; sd_port.vhd must be there.
set sdvhdl {}
foreach f {sd_phy.vhd sd_stream.vhd sd_port.vhd} { if {[file exists $f]} { lappend sdvhdl $f } }
if {[lsearch -exact $sdvhdl sd_port.vhd] < 0} { error "sd_port.vhd is missing: take the block sd-fast or sd-slow" }
set gvhdl [list \
  $g/ip/busses/vhdl_source/io_bus_pkg.vhd $g/ip/busses/vhdl_source/mem_bus_pkg.vhd \
  $g/ip/busses/vhdl_source/io_bus_splitter.vhd $g/ip/busses/vhdl_source/mem_bus_arbiter_pri_32.vhd \
  $g/cpu_unit/rvlite/vhdl_source/core_pkg.vhd $g/cpu_unit/rvlite/vhdl_source/alu_pkg.vhd \
  $g/cpu_unit/rvlite/vhdl_source/alu_branch.vhd $g/cpu_unit/rvlite/vhdl_source/alu_logical.vhd \
  $g/cpu_unit/rvlite/vhdl_source/multiply.vhd $g/cpu_unit/rvlite/vhdl_source/dsram.vhd \
  $g/cpu_unit/rvlite/vhdl_source/gprf.vhd $g/cpu_unit/rvlite/vhdl_source/csr.vhd \
  $g/cpu_unit/rvlite/vhdl_source/decode_comb.vhd $g/cpu_unit/rvlite/vhdl_source/decode.vhd \
  $g/cpu_unit/rvlite/vhdl_source/fetch.vhd $g/cpu_unit/rvlite/vhdl_source/execute.vhd \
  $g/cpu_unit/rvlite/vhdl_source/writeback.vhd $g/cpu_unit/rvlite/vhdl_source/core.vhd \
  $g/cpu_unit/rvlite/vhdl_source/icache.vhd $g/cpu_unit/rvlite/vhdl_source/bus_converter.vhd \
  bootrom_pkg.vhd $g/cpu_unit/rvlite/vhdl_source/bootrom_8k.vhd \
  cache_cfg_pkg.vhd rv_dcache.vhd rv_icache.vhd rvlite_wrapper_dc.vhd \
  $g/ip/clock/vhdl_source/fractional_div.vhd $g/ip/srl_fifo/vhdl_source/srl_fifo-xilinx.vhd \
  $g/ip/sync_fifo/vhdl_source/sync_fifo.vhd \
  $g/io/uart_lite/vhdl_source/tx.vhd $g/io/uart_lite/vhdl_source/rx.vhd \
  $g/io/uart_lite/vhdl_source/uart_peripheral_io.vhd \
  $g/io/uart_lite/vhdl_source/slip_encoder.vhd $g/io/uart_lite/vhdl_source/slip_decoder.vhd \
  $g/io/uart_lite/vhdl_source/tx_dma.vhd $g/io/uart_lite/vhdl_source/rx_dma.vhd \
  $g/io/uart_lite/vhdl_source/uart_dma.vhd \
  $g/io/spi/vhdl_source/spi.vhd \
  $g/io/spi/vhdl_source/spi_peripheral_io.vhd \
  $g/io/itu/vhdl_source/itu_pkg.vhd $g/io/itu/vhdl_source/itu.vhd \
  $g/altera/u2p_io.vhd \
  $g/ip/async_fifo/vhdl_source/gray_code_pkg.vhd $g/ip/async_fifo/vhdl_source/async_fifo_ft.vhd \
  $g/ip/synchroniser/vhdl_source/level_synchronizer.vhd \
  $g/ip/synchroniser/vhdl_source/pulse_synchronizer.vhd \
  $g/ip/memory/vhdl_source/spram.vhd \
  $g/ip/free_queue/vhdl_source/block_bus_pkg.vhd $g/ip/free_queue/vhdl_source/free_queue.vhd \
  $g/io/rmii/vhdl_source/crc32.vhd $g/io/rmii/vhdl_source/rmii_transceiver.vhd \
  $g/io/rmii/vhdl_source/eth_filter.vhd $g/io/rmii/vhdl_source/eth_transmit.vhd \
  $g/io/rmii/vhdl_source/ethernet_interface.vhd \
  $g/ip/busses/vhdl_source/endianness_pkg.vhd \
  $g/ip/memory/vhdl_source/dpram_8x16.vhd $g/ip/memory/vhdl_source/dpram_8x32.vhd usb_dpram.vhd \
  $g/altera/distributed_stack.vhd $g/altera/align_read_to_bram.vhd \
  $g/ip/nano_cpu/vhdl_source/nano_cpu_pkg.vhd $g/ip/nano_cpu/vhdl_source/nano_alu.vhd \
  $g/ip/nano_cpu/vhdl_source/nano_cpu.vhd $g/ip/nano_cpu/vhdl_source/nano.vhd \
  $g/io/usb2/vhdl_source/usb_pkg.vhd $g/io/usb2/vhdl_source/usb_cmd_pkg.vhd \
  $g/io/usb2/vhdl_source/timer.vhd $g/io/usb2/vhdl_source/token_crc.vhd \
  $g/io/usb2/vhdl_source/token_crc_19.vhd $g/io/usb2/vhdl_source/token_crc_check.vhd \
  $g/io/usb2/vhdl_source/data_crc.vhd $g/io/usb2/vhdl_source/ulpi_bus.vhd \
  $g/io/usb2/vhdl_source/ulpi_rx.vhd $g/io/usb2/vhdl_source/ulpi_tx.vhd \
  $g/io/usb2/vhdl_source/usb_host_interface.vhd $g/io/usb2/vhdl_source/host_sequencer.vhd \
  $g/io/usb2/vhdl_source/bridge_to_mem_ctrl.vhd $g/io/usb2/vhdl_source/mem_addr_counter.vhd \
  $g/io/usb2/vhdl_source/mem_remain_counter.vhd $g/io/usb2/vhdl_source/usb_memory_ctrl.vhd \
  $g/io/usb2/vhdl_source/nano_minimal_io.vhd $g/io/usb2/vhdl_source/usb_cmd_nano.vhd \
  $g/io/usb2/vhdl_source/usb_debug.vhd $g/io/usb2/vhdl_source/usb_host_nano.vhd \
  flash_gate.vhd {*}$sdvhdl ultimate_sys.vhd ]
