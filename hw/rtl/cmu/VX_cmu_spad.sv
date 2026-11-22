// CMU operand SRAM: SIZE bytes in BANKS banks of 32-byte rows (DIM fp16 per
// row); bank = high bits of the row address. Each bank does one access per
// cycle and reads win: wr_ready drops when the write's bank is read in the
// same cycle (the operand ingress keeps DXA out of the slot under compute, so
// this only happens with overlapping addresses).
//
// Two read ports for the block executor, A (streamed rows) and B (weight
// preload), each returning data READ_DELAY cycles after the request: one cycle
// in the RAM plus READ_DELAY-1 pipeline registers (Virgo spad_read_delay).
// A and B never read the same bank in one cycle in the slot layout of
// cmu_design.md 3.4; if they do, A wins and protocol_error is set.

`include "VX_platform.vh"

module VX_cmu_spad #(
    parameter DIM        = 16,
    parameter SIZE       = 65536,
    parameter BANKS      = 4,
    parameter READ_DELAY = 4,
    parameter ROWS       = SIZE / (DIM * 2),
    parameter ADDR_W     = `LOG2UP(ROWS)
) (
    input  wire                   clk,
    input  wire                   reset,

    input  wire                   wr_valid,
    output wire                   wr_ready,
    input  wire [ADDR_W-1:0]      wr_addr,
    input  wire [DIM*16-1:0]      wr_data,
    input  wire [DIM*2-1:0]       wr_byteen,

    input  wire                   ra_valid,
    input  wire [ADDR_W-1:0]      ra_addr,
    output wire [DIM*16-1:0]      ra_data,

    input  wire                   rb_valid,
    input  wire [ADDR_W-1:0]      rb_addr,
    output wire [DIM*16-1:0]      rb_data,

    output reg                    protocol_error
);
    localparam BANK_W    = `LOG2UP(BANKS);
    localparam BANK_ROWS = ROWS / BANKS;
    localparam ROW_W     = `LOG2UP(BANK_ROWS);
    `STATIC_ASSERT (`IS_POW2(BANKS) && BANKS * BANK_ROWS == ROWS, ("invalid CMU operand banks"))
    `STATIC_ASSERT (READ_DELAY >= 1, ("READ_DELAY includes the RAM cycle"))

    wire [BANK_W-1:0] wr_bank = wr_addr[ADDR_W-1 -: BANK_W];
    wire [BANK_W-1:0] ra_bank = ra_addr[ADDR_W-1 -: BANK_W];
    wire [BANK_W-1:0] rb_bank = rb_addr[ADDR_W-1 -: BANK_W];
    wire rb_lost = ra_valid && rb_valid && (ra_bank == rb_bank);

    assign wr_ready = !(ra_valid && ra_bank == wr_bank)
                   && !(rb_valid && rb_bank == wr_bank);

    wire [BANKS-1:0][DIM*16-1:0] bank_rdata;
    for (genvar b = 0; b < BANKS; ++b) begin : g_bank
        wire a_here = ra_valid && (ra_bank == BANK_W'(b));
        wire b_here = rb_valid && (rb_bank == BANK_W'(b)) && !rb_lost;
        wire w_here = wr_valid && wr_ready && (wr_bank == BANK_W'(b));
        VX_dp_ram #(
            .DATAW   (DIM * 16),
            .SIZE    (BANK_ROWS),
            .WRENW   (DIM * 2),
            .OUT_REG (1),
            .RDW_MODE("R")
        ) mem (
            .clk   (clk),
            .reset (reset),
            .read  (a_here || b_here),
            .write (w_here),
            .wren  (wr_byteen),
            .waddr (wr_addr[ROW_W-1:0]),
            .wdata (wr_data),
            .raddr (a_here ? ra_addr[ROW_W-1:0] : rb_addr[ROW_W-1:0]),
            .rdata (bank_rdata[b])
        );
    end

    // Route each bank's read data back to its port, then delay the rest.
    reg [BANK_W-1:0] ra_bank_r, rb_bank_r;
    always @(posedge clk) begin
        ra_bank_r <= ra_bank;
        rb_bank_r <= rb_bank;
        if (reset) begin
            protocol_error <= 1'b0;
        end else if (rb_lost) begin
            protocol_error <= 1'b1;
        end
    end

    VX_pipe_register #(
        .DATAW (2 * DIM * 16),
        .DEPTH (READ_DELAY - 1)
    ) delay (
        .clk      (clk),
        .reset    (reset),
        .enable   (1'b1),
        .data_in  ({bank_rdata[ra_bank_r], bank_rdata[rb_bank_r]}),
        .data_out ({ra_data, rb_data})
    );

endmodule
