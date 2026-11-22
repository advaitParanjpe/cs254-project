// CMU datapath: operand SRAM, systolic array, accumulator SRAM and the block
// executor between Person B's sequencer and the array (cmu_design.md 3.4).
//
// Block op: one DIM x DIM block of B against m rows of A, added into m
// accumulator rows. Field names and 32-bit widths follow VX_cmu_sequencer.
//   B rows   b_addr + r * b_stride,   r = 0..DIM-1 (K within the block)
//   A rows   a_addr + i * a_stride,   i = 0..m-1
//   C rows   acc_addr + i * acc_stride; accumulate = 0 overwrites them
// Timing: an op accepted at cycle t reads its B rows (row DIM-1 first) at
// t+1 .. t+DIM and its A rows from t+DIM+1, so its array flip is at
// t + DIM + READ_DELAY + 1. The next op may be accepted max(m, DIM) cycles
// later; its B reads then overlap this op's A stream on the other read port.
// block_done_valid/tag pulse when the op's last C row is written; ops finish
// in the order they were accepted. Nothing assumes a fixed latency elsewhere.
//
// Operand SRAM write port: from VX_cmu_operand_ingress (32-byte rows).
// Accumulator read port: for the C writer, data the cycle after the request.

`include "VX_platform.vh"

module VX_cmu_datapath #(
    parameter DIM        = 16,
    parameter TILE_M     = 128,
    parameter SPAD_SIZE  = 65536,
    parameter SPAD_BANKS = 4,
    parameter ACC_SIZE   = 32768,
    parameter READ_DELAY = 4,
    parameter OUT_DELAY  = 1,
    parameter SPAD_ROWS  = SPAD_SIZE / (DIM * 2),
    parameter SPAD_ADDR_W = `LOG2UP(SPAD_ROWS),
    parameter ACC_ROWS   = ACC_SIZE / (DIM * 4),
    parameter ACC_ROW_W  = `LOG2UP(ACC_ROWS)
) (
    input  wire                     clk,
    input  wire                     reset,

    // operand SRAM write (operand ingress)
    input  wire                     wr_valid,
    output wire                     wr_ready,
    input  wire [SPAD_ADDR_W-1:0]   wr_addr,
    input  wire [DIM*16-1:0]        wr_data,
    input  wire [DIM*2-1:0]         wr_byteen,

    // block ops (sequencer)
    input  wire                     block_valid,
    output wire                     block_ready,
    input  wire [31:0]              block_a_addr,
    input  wire [31:0]              block_a_stride,
    input  wire [31:0]              block_b_addr,
    input  wire [31:0]              block_b_stride,
    input  wire [31:0]              block_acc_addr,
    input  wire [31:0]              block_acc_stride,
    input  wire [31:0]              block_m,
    input  wire                     block_accumulate,
    input  wire [31:0]              block_tag,
    output wire                     block_done_valid,
    output wire [31:0]              block_done_tag,

    // accumulator read (C writer)
    input  wire                     acc_rd_valid,
    output wire                     acc_rd_ready,
    input  wire [ACC_ROW_W-1:0]     acc_rd_row,
    output wire [DIM*32-1:0]        acc_rd_data,

    output wire                     protocol_error
);
    localparam M_W   = `CLOG2(TILE_M + 1);
    localparam S_W   = `CLOG2(DIM + TILE_M + 1);
    localparam SP_W  = `CLOG2(TILE_M + 1);       // spacing counter
    localparam META_W = 1 + 1 + 1 + ACC_ROW_W + 32;   // flip, last, accumulate, row, tag

    // ---------------------------------------------------------------------
    // Block executor: two entries; at most one is reading B rows and at most
    // one is reading A rows at any time (ops are >= DIM cycles apart).
    // ---------------------------------------------------------------------

    reg [SP_W-1:0] wait_r;          // cycles until the next op may be accepted
    reg            alloc_r;         // entry the next op goes to
    reg [1:0]      e_active;
    reg [1:0][S_W-1:0]         e_s;        // 1..DIM: B rows, DIM+1..DIM+m: A rows
    reg [1:0][M_W-1:0]         e_m;
    reg [1:0][SPAD_ADDR_W-1:0] e_a_ptr, e_b_ptr;
    reg [1:0][SPAD_ADDR_W-1:0] e_a_stride, e_b_stride;
    reg [1:0][ACC_ROW_W-1:0]   e_acc_ptr, e_acc_stride;
    reg [1:0]                  e_accumulate;
    reg [1:0][31:0]            e_tag;

    // Addresses and strides wrap at the SRAM size; only m is range-checked.
    `UNUSED_VAR ({block_a_addr[31:SPAD_ADDR_W], block_a_stride[31:SPAD_ADDR_W]})
    `UNUSED_VAR ({block_acc_addr[31:ACC_ROW_W], block_acc_stride[31:ACC_ROW_W]})

    wire m_ok = (block_m != 0) && (block_m <= TILE_M);
    assign block_ready = (wait_r == 0) && !e_active[alloc_r];
    wire accept = block_valid && block_ready;
    wire [SP_W-1:0] spacing = (block_m[M_W-1:0] > M_W'(DIM)) ? SP_W'(block_m[M_W-1:0]) : SP_W'(DIM);

    // per-entry phase this cycle
    wire [1:0] e_b_phase, e_a_phase;
    for (genvar e = 0; e < 2; ++e) begin : g_phase
        assign e_b_phase[e] = e_active[e] && (e_s[e] >= S_W'(1)) && (e_s[e] <= S_W'(DIM));
        assign e_a_phase[e] = e_active[e] && (e_s[e] > S_W'(DIM));
    end
    wire rb_valid = |e_b_phase;
    wire rb_sel   = e_b_phase[1];
    wire ra_valid = |e_a_phase;
    wire ra_sel   = e_a_phase[1];
    wire [SPAD_ADDR_W-1:0] rb_addr = e_b_ptr[rb_sel];
    wire [SPAD_ADDR_W-1:0] ra_addr = e_a_ptr[ra_sel];
    wire [S_W-1:0] a_index = e_s[ra_sel] - S_W'(DIM + 1);     // A row i
    wire a_first = (a_index == 0);
    wire a_last  = (a_index == S_W'(e_m[ra_sel]) - S_W'(1));

    reg exec_error;
    always @(posedge clk) begin
        if (reset) begin
            wait_r     <= '0;
            alloc_r    <= 1'b0;
            e_active   <= '0;
            exec_error <= 1'b0;
        end else begin
            if (wait_r != 0) begin
                wait_r <= wait_r - SP_W'(1);
            end
            for (int e = 0; e < 2; ++e) begin
                if (e_active[e]) begin
                    e_s[e] <= e_s[e] + S_W'(1);
                    if (e_b_phase[e] && e_s[e] != S_W'(DIM)) begin
                        e_b_ptr[e] <= e_b_ptr[e] - e_b_stride[e];
                    end
                    if (e_a_phase[e]) begin
                        e_a_ptr[e]   <= e_a_ptr[e] + e_a_stride[e];
                        e_acc_ptr[e] <= e_acc_ptr[e] + e_acc_stride[e];
                        if (e_s[e] == S_W'(DIM) + S_W'(e_m[e])) begin
                            e_active[e] <= 1'b0;
                        end
                    end
                end
            end
            if (accept) begin
                wait_r                <= spacing - SP_W'(1);
                alloc_r               <= ~alloc_r;
                e_active[alloc_r]     <= 1'b1;
                e_s[alloc_r]          <= S_W'(1);
                e_m[alloc_r]          <= block_m[M_W-1:0];
                // B rows go last to first: start at row DIM-1
                e_b_ptr[alloc_r]      <= SPAD_ADDR_W'(block_b_addr + (DIM - 1) * block_b_stride);
                e_b_stride[alloc_r]   <= SPAD_ADDR_W'(block_b_stride);
                e_a_ptr[alloc_r]      <= SPAD_ADDR_W'(block_a_addr);
                e_a_stride[alloc_r]   <= SPAD_ADDR_W'(block_a_stride);
                e_acc_ptr[alloc_r]    <= ACC_ROW_W'(block_acc_addr);
                e_acc_stride[alloc_r] <= ACC_ROW_W'(block_acc_stride);
                e_accumulate[alloc_r] <= block_accumulate;
                e_tag[alloc_r]        <= block_tag;
                if (!m_ok) begin
                    exec_error <= 1'b1;
                end
            end
            if ((e_b_phase == 2'b11) || (e_a_phase == 2'b11)) begin
                exec_error <= 1'b1;
            end
        end
    end

    // ---------------------------------------------------------------------
    // Operand SRAM
    // ---------------------------------------------------------------------

    wire [DIM*16-1:0] ra_data, rb_data;
    wire spad_error;

    VX_cmu_spad #(
        .DIM        (DIM),
        .SIZE       (SPAD_SIZE),
        .BANKS      (SPAD_BANKS),
        .READ_DELAY (READ_DELAY)
    ) spad (
        .clk            (clk),
        .reset          (reset),
        .wr_valid       (wr_valid),
        .wr_ready       (wr_ready),
        .wr_addr        (wr_addr),
        .wr_data        (wr_data),
        .wr_byteen      (wr_byteen),
        .ra_valid       (ra_valid),
        .ra_addr        (ra_addr),
        .ra_data        (ra_data),
        .rb_valid       (rb_valid),
        .rb_addr        (rb_addr),
        .rb_data        (rb_data),
        .protocol_error (spad_error)
    );

    // Request-side tags, delayed with the SRAM read: A row metadata and
    // whether a B row is arriving.
    wire                a_valid_d, b_valid_d;
    wire [META_W-1:0]   a_meta_d;
    VX_pipe_register #(
        .DATAW  (2 + META_W),
        .RESETW (2),
        .DEPTH  (READ_DELAY)
    ) req_delay (
        .clk      (clk),
        .reset    (reset),
        .enable   (1'b1),
        .data_in  ({ra_valid, rb_valid,
                    a_first, a_last, e_accumulate[ra_sel], e_acc_ptr[ra_sel], e_tag[ra_sel]}),
        .data_out ({a_valid_d, b_valid_d, a_meta_d})
    );

    // ---------------------------------------------------------------------
    // Systolic array
    // ---------------------------------------------------------------------

    wire                 out_valid;
    wire [DIM-1:0][31:0] out_data;
    wire [META_W-1:0]    out_meta;

    VX_cmu_array #(
        .DIM       (DIM),
        .META_W    (META_W - 1),
        .OUT_DELAY (OUT_DELAY)
    ) array (
        .clk       (clk),
        .reset     (reset),
        .a_valid   (a_valid_d),
        .a_data    (ra_data),
        .w_data    (b_valid_d ? rb_data : '0),
        .flip      (a_valid_d && a_meta_d[META_W-1]),
        .meta_in   (a_meta_d[META_W-2:0]),
        .out_valid (out_valid),
        .out_data  (out_data),
        .meta_out  (out_meta[META_W-2:0])
    );
    assign out_meta[META_W-1] = 1'b0;
    `UNUSED_VAR (out_meta[META_W-1])

    // ---------------------------------------------------------------------
    // Accumulator SRAM
    // ---------------------------------------------------------------------

    wire acc_error;
    wire [ACC_ROW_W-1:0] out_row = out_meta[32 +: ACC_ROW_W];

    VX_cmu_acc #(
        .DIM   (DIM),
        .ROWS  (ACC_ROWS),
        .TAG_W (32)
    ) acc (
        .clk            (clk),
        .reset          (reset),
        .wr_valid       (out_valid),
        .wr_row         (out_row),
        .wr_data        (out_data),
        .wr_accumulate  (out_meta[32 + ACC_ROW_W]),
        .wr_last        (out_meta[32 + ACC_ROW_W + 1]),
        .wr_tag         (out_meta[31:0]),
        .done_valid     (block_done_valid),
        .done_tag       (block_done_tag),
        .rd_valid       (acc_rd_valid),
        .rd_ready       (acc_rd_ready),
        .rd_row         (acc_rd_row),
        .rd_data        (acc_rd_data),
        .protocol_error (acc_error)
    );

    assign protocol_error = exec_error || spad_error || acc_error;

endmodule
