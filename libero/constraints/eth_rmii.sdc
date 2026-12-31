# RMII 50 MHz reference clock on N14 (propagates automatically through CLKINT -> GB[1])
create_clock -name {eth_clocks_ref_clk} -period 20.000 [ get_ports { eth_clocks_ref_clk } ]

# Declare sys_clk (100 MHz CCC) and eth_clocks_ref_clk (50 MHz external PHY osc) asynchronous
# so SmartTime times each domain internally without falsely timing Gray-code CDC FIFOs
set_clock_groups -asynchronous \
    -group [ get_clocks { sf2_clk_rst/CCC_0/FAB_CCC_0_0/GL0 } ] \
    -group [ get_clocks { eth_clocks_ref_clk } ]

# RMII 1.2 I/O timing budgets relative to 50 MHz REF_CLK rising edge:
#   TX -> DP83848 needs >= 4 ns setup (max 4.0) and >= 2 ns hold (min -2.0) => 2 ns <= Tco <= 16 ns
#   RX <- PHY drives data 2..14 ns after REF_CLK rising edge
set_output_delay -clock {eth_clocks_ref_clk} -max  4.0 [ get_ports { eth_tx_en eth_tx_data[0] eth_tx_data[1] } ]
set_output_delay -clock {eth_clocks_ref_clk} -min -2.0 [ get_ports { eth_tx_en eth_tx_data[0] eth_tx_data[1] } ]

set_input_delay  -clock {eth_clocks_ref_clk} -max 14.0 [ get_ports { eth_crs_dv eth_rx_data[0] eth_rx_data[1] } ]
set_input_delay  -clock {eth_clocks_ref_clk} -min  2.0 [ get_ports { eth_crs_dv eth_rx_data[0] eth_rx_data[1] } ]

# Low-speed software bit-banged MDIO management bus
set_false_path -to   [ get_ports { eth_mdc eth_mdio } ]
set_false_path -from [ get_ports { eth_mdio } ]