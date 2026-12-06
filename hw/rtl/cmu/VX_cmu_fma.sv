// CMU cell arithmetic: y = a * w + c, with fp16 a and w and fp32 c and y.
//
// Matches Gemmini's FloatArithmetic.mac as Virgo configures it (fp16 inputs,
// fp32 spatial-array output): both fp16 operands are widened to fp32 (exact),
// then one fused multiply-add rounds once, round-to-nearest-even, tininess
// after rounding. NaN results are the RISC-V canonical NaN (0x7fc00000).
//
// Combinational, as Gemmini's PE is (tile_latency = 0 in Virgo's config); the
// mesh registers between cells live in VX_cmu_pe.
//
// Built from HardFloat's mulAddRecFNToRaw_preMul / _postMul with a plain
// multiply-add between them. That is the original Berkeley mulAddRecFN; the
// bsg variant in third_party wraps the same two stages around BaseJump
// modules (bsg_mul_add_unsigned, bsg_dff_chain) that this tree does not have.

`include "VX_platform.vh"
`include "HardFloat_consts.vi"

module VX_cmu_fma (
    input  wire [15:0] a,   // fp16
    input  wire [15:0] w,   // fp16
    input  wire [31:0] c,   // fp32
    output wire [31:0] y    // fp32
);
    localparam IN_EXPW  = 5;
    localparam IN_SIGW  = 11;
    localparam EXPW     = 8;
    localparam SIGW     = 24;
    localparam IN_RECW  = IN_EXPW + IN_SIGW + 1;
    localparam RECW     = EXPW + SIGW + 1;
    localparam DISTW    = $clog2(SIGW + 1);

    wire control = `flControl_tininessAfterRounding;
    wire [2:0] rm = `round_near_even;

    // fp16 -> recoded fp16 -> recoded fp32 (exact widening)
    wire [IN_RECW-1:0] a_rec16, w_rec16;
    wire [RECW-1:0] a_rec, w_rec, c_rec;
    wire [4:0] a_cvt_flags, w_cvt_flags;

    fNToRecFN #(.expWidth(IN_EXPW), .sigWidth(IN_SIGW)) cvt_a16 (.in(a), .out(a_rec16));
    fNToRecFN #(.expWidth(IN_EXPW), .sigWidth(IN_SIGW)) cvt_w16 (.in(w), .out(w_rec16));

    recFNToRecFN #(
        .inExpWidth (IN_EXPW), .inSigWidth (IN_SIGW),
        .outExpWidth(EXPW),    .outSigWidth(SIGW)
    ) widen_a (
        .control(control), .in(a_rec16), .roundingMode(rm),
        .out(a_rec), .exceptionFlags(a_cvt_flags)
    );

    recFNToRecFN #(
        .inExpWidth (IN_EXPW), .inSigWidth (IN_SIGW),
        .outExpWidth(EXPW),    .outSigWidth(SIGW)
    ) widen_w (
        .control(control), .in(w_rec16), .roundingMode(rm),
        .out(w_rec), .exceptionFlags(w_cvt_flags)
    );

    fNToRecFN #(.expWidth(EXPW), .sigWidth(SIGW)) cvt_c (.in(c), .out(c_rec));

    // Fused multiply-add
    wire [SIGW-1:0]       mul_a, mul_b;
    wire [2*SIGW-1:0]     mul_c;
    wire [2*SIGW:0]       mul_sum;
    wire [5:0]            compact_state;
    wire signed [EXPW+1:0] pre_sexp;
    wire [DISTW-1:0]      cdom_align_dist;
    wire [SIGW+1:0]       high_aligned_sig_c;

    mulAddRecFNToRaw_preMul #(.expWidth(EXPW), .sigWidth(SIGW), .imulEn(0)) pre_mul (
        .control                 (control),
        .op                      (3'b000),   // a * b + c
        .a                       (a_rec),
        .b                       (w_rec),
        .c                       (c_rec),
        .roundingMode            (rm),
        .mulAddA                 (mul_a),
        .mulAddB                 (mul_b),
        .mulAddC                 (mul_c),
        .intermed_compactState   (compact_state),
        .intermed_sExp           (pre_sexp),
        .intermed_CDom_CAlignDist(cdom_align_dist),
        .intermed_highAlignedSigC(high_aligned_sig_c)
    );

    assign mul_sum = mul_a * mul_b + {1'b0, mul_c};

    wire raw_invalid, raw_is_nan, raw_is_inf, raw_is_zero, raw_sign;
    wire signed [EXPW+1:0] raw_sexp;
    wire [SIGW+2:0] raw_sig;

    mulAddRecFNToRaw_postMul #(.expWidth(EXPW), .sigWidth(SIGW)) post_mul (
        .intermed_compactState   (compact_state),
        .intermed_sExp           (pre_sexp),
        .intermed_CDom_CAlignDist(cdom_align_dist),
        .intermed_highAlignedSigC(high_aligned_sig_c),
        .mulAddResult            (mul_sum),
        .roundingMode            (rm),
        .invalidExc              (raw_invalid),
        .out_isNaN               (raw_is_nan),
        .out_isInf               (raw_is_inf),
        .out_isZero              (raw_is_zero),
        .out_sign                (raw_sign),
        .out_sExp                (raw_sexp),
        .out_sig                 (raw_sig)
    );

    wire [RECW-1:0] y_rec;
    wire [4:0] y_flags;

    roundRawFNToRecFN #(.expWidth(EXPW), .sigWidth(SIGW), .options(0)) round (
        .control       (control),
        .invalidExc    (raw_invalid),
        .infiniteExc   (1'b0),
        .in_isNaN      (raw_is_nan),
        .in_isInf      (raw_is_inf),
        .in_isZero     (raw_is_zero),
        .in_sign       (raw_sign),
        .in_sExp       (raw_sexp),
        .in_sig        (raw_sig),
        .roundingMode  (rm),
        .out           (y_rec),
        .exceptionFlags(y_flags)
    );

    recFNToFN #(.expWidth(EXPW), .sigWidth(SIGW)) cvt_y (.in(y_rec), .out(y));

    // Gemmini drops the exception flags; so do we.
    `UNUSED_VAR (a_cvt_flags)
    `UNUSED_VAR (w_cvt_flags)
    `UNUSED_VAR (y_flags)

endmodule
