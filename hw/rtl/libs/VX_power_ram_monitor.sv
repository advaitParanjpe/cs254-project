`ifdef POWER_TRACE
// Optional simulation-only bank access counters; never part of synthesis.
module VX_power_ram_monitor #(
    parameter DATAW=1, SIZE=1, WRENW=1, OUT_REG=0,
    parameter RADDR_REG=0, LUTRAM=0, DUAL_PORT=0
) (
    input wire clk, reset, read, write,
    input wire [WRENW-1:0] wren
);
    import "DPI-C" function int vx_power_window();
    longint unsigned reads = 0, writes = 0, written_bits = 0;
    always @(posedge clk) begin
        if (!reset && vx_power_window() != 0) begin
            if (read) reads <= reads + 1;
            if (write && (|wren)) begin
                writes <= writes + 1;
                written_bits <= written_bits + 64'($countones(wren)) * (DATAW / WRENW);
            end
        end
    end
    final $display("POWER_RAM: %m width=%0d depth=%0d dual=%0d out_reg=%0d raddr_reg=%0d lutram=%0d reads=%0d writes=%0d written_bits=%0d", DATAW, SIZE, DUAL_PORT, OUT_REG, RADDR_REG, LUTRAM, reads, writes, written_bits);
endmodule
`endif
