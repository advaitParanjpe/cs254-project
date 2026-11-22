// CMU accumulator arithmetic: y = a + b in fp32, round-to-nearest-even,
// tininess after rounding, RISC-V canonical NaN. Matches Gemmini's
// FloatArithmetic `+` (HardFloat AddRecFN), which its accumulator memory uses
// to add a block's partial sums into the stored C row. Combinational.

`include "VX_platform.vh"
`include "HardFloat_consts.vi"

module VX_cmu_fadd (
    input  wire [31:0] a,
    input  wire [31:0] b,
    output wire [31:0] y
);
    localparam EXPW = 8;
    localparam SIGW = 24;
    localparam RECW = EXPW + SIGW + 1;

    wire [RECW-1:0] a_rec, b_rec, y_rec;
    wire [4:0] flags;

    fNToRecFN #(.expWidth(EXPW), .sigWidth(SIGW)) cvt_a (.in(a), .out(a_rec));
    fNToRecFN #(.expWidth(EXPW), .sigWidth(SIGW)) cvt_b (.in(b), .out(b_rec));

    addRecFN #(.expWidth(EXPW), .sigWidth(SIGW)) add (
        .control       (`flControl_tininessAfterRounding),
        .subOp         (1'b0),
        .a             (a_rec),
        .b             (b_rec),
        .roundingMode  (`round_near_even),
        .out           (y_rec),
        .exceptionFlags(flags)
    );

    recFNToFN #(.expWidth(EXPW), .sigWidth(SIGW)) cvt_y (.in(y_rec), .out(y));

    `UNUSED_VAR (flags)

endmodule
