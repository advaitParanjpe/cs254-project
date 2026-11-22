// CMU systolic array: a DIM x DIM weight-stationary mesh of VX_cmu_pe with the
// skew and deskew around it (Gemmini Mesh + MeshWithDelays, Virgo settings:
// one register between cells, mesh_output_delay = OUT_DELAY).
//
// Logical (unskewed) interface, one row per cycle:
//   a_valid/a_data  one row of A; element r feeds mesh row r (row r is
//                   delayed r cycles inside).
//   w_data          one row of B being preloaded; element c feeds column c
//                   (column c is delayed c cycles inside). For a block whose
//                   first A row is presented at cycle T, B row r of that block
//                   must be presented at cycle T-1-r (row 15 first).
//   flip            this cycle's A row is the first of a new block: the
//                   weights preloaded over the previous 16 cycles take over.
//   meta_in         carried unchanged with the A row.
// Output, LATENCY cycles after the A row was presented:
//   out_valid/out_data/meta_out with out_data[c] = sum over r of
//   A[r] * W[r][c], accumulated down the column, row 0 first, one fused
//   multiply-add (round-to-nearest-even) per cell, starting from +0.
//
// The mesh always runs (its valid inputs are tied high): rows without an A row
// carry zeros, which keeps the weight-preload chain moving; out_valid marks
// the real rows. Consecutive flips must be at least DIM cycles apart, because
// a preload takes DIM cycles of w_data.

`include "VX_platform.vh"

module VX_cmu_array #(
    parameter DIM       = 16,
    parameter META_W    = 1,
    parameter OUT_DELAY = 1,
    parameter LATENCY   = 2 * DIM - 1 + OUT_DELAY
) (
    input  wire                     clk,
    input  wire                     reset,

    input  wire                     a_valid,
    input  wire [DIM-1:0][15:0]     a_data,
    input  wire [DIM-1:0][15:0]     w_data,
    input  wire                     flip,
    input  wire [META_W-1:0]        meta_in,

    output wire                     out_valid,
    output wire [DIM-1:0][31:0]     out_data,
    output wire [META_W-1:0]        meta_out
);
    `STATIC_ASSERT (LATENCY == 2 * DIM - 1 + OUT_DELAY, ("LATENCY is fixed by DIM and OUT_DELAY"))

    // Weight-select state: toggles on every flip, column c sees it c cycles later.
    reg  prop_r;
    wire prop_now = prop_r ^ flip;
    always @(posedge clk) begin
        if (reset) begin
            prop_r <= 1'b0;
        end else begin
            prop_r <= prop_now;
        end
    end

    // Mesh wiring: h = horizontal (A), v = vertical (B partial sums, weights,
    // select, valid). [r][c] is the input of cell (r, c); index DIM is the
    // output edge.
    wire [DIM-1:0][DIM:0][15:0] a_h;
    wire [DIM:0][DIM-1:0][31:0] b_v;
    wire [DIM:0][DIM-1:0][15:0] d_v;
    wire [DIM:0][DIM-1:0]       p_v;
    wire [DIM:0][DIM-1:0]       v_v;

    for (genvar r = 0; r < DIM; ++r) begin : g_a_skew
        VX_pipe_register #(
            .DATAW (16),
            .DEPTH (r)
        ) skew (
            .clk      (clk),
            .reset    (reset),
            .enable   (1'b1),
            .data_in  (a_valid ? a_data[r] : 16'h0),
            .data_out (a_h[r][0])
        );
    end

    for (genvar c = 0; c < DIM; ++c) begin : g_top
        VX_pipe_register #(
            .DATAW (16 + 1),
            .DEPTH (c)
        ) skew (
            .clk      (clk),
            .reset    (reset),
            .enable   (1'b1),
            .data_in  ({w_data[c], prop_now}),
            .data_out ({d_v[0][c], p_v[0][c]})
        );
        assign b_v[0][c] = 32'h0;     // no bias: every column sum starts at +0
        assign v_v[0][c] = 1'b1;      // the mesh always runs
    end

    for (genvar r = 0; r < DIM; ++r) begin : g_row
        for (genvar c = 0; c < DIM; ++c) begin : g_col
            VX_cmu_pe pe (
                .clk       (clk),
                .reset     (reset),
                .in_valid  (v_v[r][c]),
                .in_a      (a_h[r][c]),
                .in_b      (b_v[r][c]),
                .in_d      (d_v[r][c]),
                .in_prop   (p_v[r][c]),
                .out_valid (v_v[r+1][c]),
                .out_a     (a_h[r][c+1]),
                .out_b     (b_v[r+1][c]),
                .out_d     (d_v[r+1][c]),
                .out_prop  (p_v[r+1][c])
            );
        end
    end

    // Output register (mesh_output_delay) plus deskew: column c waits
    // DIM-1-c more cycles so a row's DIM results leave together.
    for (genvar c = 0; c < DIM; ++c) begin : g_out
        VX_pipe_register #(
            .DATAW (32),
            .DEPTH (OUT_DELAY + DIM - 1 - c)
        ) deskew (
            .clk      (clk),
            .reset    (reset),
            .enable   (1'b1),
            .data_in  (b_v[DIM][c]),
            .data_out (out_data[c])
        );
    end

    // The row's valid bit and metadata travel alongside.
    VX_pipe_register #(
        .DATAW  (1 + META_W),
        .RESETW (1),
        .DEPTH  (LATENCY)
    ) meta_pipe (
        .clk      (clk),
        .reset    (reset),
        .enable   (1'b1),
        .data_in  ({a_valid, meta_in}),
        .data_out ({out_valid, meta_out})
    );

    // Unused mesh edges
    for (genvar r = 0; r < DIM; ++r) begin : g_unused_a
        `UNUSED_VAR (a_h[r][DIM])
    end
    `UNUSED_VAR (d_v[DIM])
    `UNUSED_VAR (p_v[DIM])
    `UNUSED_VAR (v_v[DIM])

endmodule
