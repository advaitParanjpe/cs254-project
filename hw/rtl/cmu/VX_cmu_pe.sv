// CMU processing element: one cell of the 16x16 weight-stationary array.
//
// A port-for-port copy of Gemmini's PE in WS dataflow plus the mesh pipeline
// register in front of it (Gemmini Mesh.scala with tile_latency = 0, the value
// Virgo's WithRadianceGemmini sets):
//
//   a     fp16 activation, flows left to right; registered every cycle.
//   b     fp32 partial sum, flows top to bottom; out_b = a * w_active + b.
//   d     fp16 weight being preloaded, flows top to bottom through the cell's
//         inactive weight register (out_d is that register's old value, so a
//         weight moves one row per two valid cycles).
//   prop  selects the weight registers: 1 -> w2 active, d loads w1;
//                                       0 -> w1 active, d loads w2.
//         It flows down one row per valid cycle, so a flip reaches row r one
//         cycle after row r-1, in step with the skewed rows of A.
//   valid flows down every cycle. b, d and prop are captured, and the weight
//         registers written, only on valid cycles (Gemmini's pipe() and the
//         PE's "when (!valid) hold" rule).
//
// Weight registers and data pipeline registers have no reset, as in Gemmini;
// only valid is reset.

`include "VX_platform.vh"

// keep_hierarchy: synthesis flattens inside the cell but keeps the 256 cells
// as instances of one module (a tile, as a systolic array is laid out), so the
// cell is optimized once with its HardFloat submodules flattened, and a
// flattened 16x16 array does not need ~10 GB in Yosys.
(* keep_hierarchy = "yes" *)
module VX_cmu_pe (
    input  wire        clk,
    input  wire        reset,

    input  wire        in_valid,
    input  wire [15:0] in_a,
    input  wire [31:0] in_b,
    input  wire [15:0] in_d,
    input  wire        in_prop,

    output wire        out_valid,
    output wire [15:0] out_a,
    output wire [31:0] out_b,
    output wire [15:0] out_d,
    output wire        out_prop
);
    // Keep each cell a separate Verilator class: 256 inlined copies of the
    // HardFloat multiply-add make the array's C++ model very slow to compile.
    /* verilator no_inline_module */
    // Mesh pipeline register in front of the cell
    reg        valid_r;
    reg [15:0] a_r;
    reg [31:0] b_r;
    reg [15:0] d_r;
    reg        prop_r;

    always @(posedge clk) begin
        if (reset) begin
            valid_r <= 1'b0;
        end else begin
            valid_r <= in_valid;
        end
        a_r <= in_a;
        if (in_valid) begin
            b_r    <= in_b;
            d_r    <= in_d;
            prop_r <= in_prop;
        end
    end

    // Double-buffered weights
    reg [15:0] w1, w2;

    always @(posedge clk) begin
        if (valid_r) begin
            if (prop_r) begin
                w1 <= d_r;
            end else begin
                w2 <= d_r;
            end
        end
    end

    wire [15:0] w_active = prop_r ? w2 : w1;

    VX_cmu_fma fma (
        .a (a_r),
        .w (w_active),
        .c (b_r),
        .y (out_b)
    );

    assign out_valid = valid_r;
    assign out_a     = a_r;
    assign out_d     = prop_r ? w1 : w2;
    assign out_prop  = prop_r;

endmodule
