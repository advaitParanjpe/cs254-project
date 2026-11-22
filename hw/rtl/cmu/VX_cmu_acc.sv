// CMU accumulator SRAM: ROWS rows of DIM fp32 values (one 16-wide C chunk per
// row; ACC_SIZE = ROWS * DIM * 4 bytes, 32 KB by default).
//
// Write side, one row per cycle from the array, ACC_LATENCY = 3 cycles:
//   cycle 0  a row arrives; if it accumulates, its row is read
//   cycle 1  old + new (DIM fp32 adds) or, for an overwrite, the new row
//   cycle 2  the row is written; done_valid/done_tag pulse for a block's
//            last row
// Two accumulating rows to one address less than 3 cycles apart would read
// stale data. The block executor never does that (block ops on one row are at
// least DIM cycles apart); it sets the sticky protocol_error.
//
// Read side, for the C writer: rd_valid/rd_ready/rd_row, rd_data the next
// cycle. The add path has the single read port first, so rd_ready drops in a
// cycle where a row accumulates; the sequencer never overlaps the two anyway.

`include "VX_platform.vh"

module VX_cmu_acc #(
    parameter DIM   = 16,
    parameter ROWS  = 512,
    parameter TAG_W = 32,
    parameter ROW_W = `LOG2UP(ROWS)
) (
    input  wire                 clk,
    input  wire                 reset,

    input  wire                 wr_valid,
    input  wire [ROW_W-1:0]     wr_row,
    input  wire [DIM-1:0][31:0] wr_data,
    input  wire                 wr_accumulate,
    input  wire                 wr_last,
    input  wire [TAG_W-1:0]     wr_tag,

    output wire                 done_valid,
    output wire [TAG_W-1:0]     done_tag,

    input  wire                 rd_valid,
    output wire                 rd_ready,
    input  wire [ROW_W-1:0]     rd_row,
    output wire [DIM-1:0][31:0] rd_data,   // the cycle after rd_valid && rd_ready

    output reg                  protocol_error
);
    // stage 1 and 2 registers
    reg                 s1_valid, s2_valid;
    reg [ROW_W-1:0]     s1_row,   s2_row;
    reg [DIM-1:0][31:0] s1_data,  s2_data;
    reg                 s1_acc;
    reg                 s1_last,  s2_last;
    reg [TAG_W-1:0]     s1_tag,   s2_tag;

    wire rmw_read = wr_valid && wr_accumulate;
    assign rd_ready = !rmw_read;
    wire c_read = rd_valid && rd_ready;

    wire [DIM-1:0][31:0] ram_rdata;

    VX_dp_ram #(
        .DATAW   (DIM * 32),
        .SIZE    (ROWS),
        .OUT_REG (1),
        .RDW_MODE("R")     // read data is the row as it was at the read edge
    ) mem (
        .clk   (clk),
        .reset (reset),
        .read  (rmw_read || c_read),
        .write (s2_valid),
        .wren  (1'b1),
        .waddr (s2_row),
        .wdata (s2_data),
        .raddr (rmw_read ? wr_row : rd_row),
        .rdata (ram_rdata)
    );
    assign rd_data = ram_rdata;

    // old + new, per column
    wire [DIM-1:0][31:0] sum;
    for (genvar c = 0; c < DIM; ++c) begin : g_add
        VX_cmu_fadd add (
            .a (ram_rdata[c]),
            .b (s1_data[c]),
            .y (sum[c])
        );
    end

    always @(posedge clk) begin
        if (reset) begin
            s1_valid       <= 1'b0;
            s2_valid       <= 1'b0;
            protocol_error <= 1'b0;
        end else begin
            s1_valid <= wr_valid;
            s2_valid <= s1_valid;
            if (rmw_read && ((s1_valid && s1_row == wr_row) || (s2_valid && s2_row == wr_row))) begin
                protocol_error <= 1'b1;
            end
        end
        s1_row  <= wr_row;
        s1_data <= wr_data;
        s1_acc  <= wr_accumulate;
        s1_last <= wr_last;
        s1_tag  <= wr_tag;
        s2_row  <= s1_row;
        s2_data <= s1_acc ? sum : s1_data;
        s2_last <= s1_last;
        s2_tag  <= s1_tag;
    end

    assign done_valid = s2_valid && s2_last;
    assign done_tag   = s2_tag;

endmodule
