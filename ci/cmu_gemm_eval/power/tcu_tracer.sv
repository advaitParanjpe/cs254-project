// Port traces of the baseline tensor unit for gate-level power (cmu_design.md
// 8.7), bound into an RTL simulation (rtlsim) of the Hopper-style design:
//   RTL_EXTRA_SRCS=<this file> (environment); run with tcu_trace/ in the run directory
// The traces go to tcu_trace/ in the run directory when it exists (none
// otherwise): rtlsim never calls Verilated::commandArgs, and Verilator aborts a
// model that reads plusargs without it.
// tcu_port_tracer, bound into every VX_tcu_unit, writes the ports of the
// synthesis wrapper VX_tcu_unit_top (hw/unittest/tcu_unit), one file per core,
// for replay into the whole mapped unit (tcu_power.sh).
// Format: gen_tb.py's; one line per rising edge, values just before it.

`include "VX_define.vh"

module tcu_port_tracer import VX_gpu_pkg::*, VX_tcu_pkg::*; (
    input wire        clk,
    input wire        reset,
    input wire        dispatch_valid,
    input dispatch_t  dispatch_data,     // all fields, incl. cta_id and the WGMMA uop args
    input wire        dispatch_ready,
    input wire        commit_valid,
    input commit_t    commit_data,
    input wire        commit_ready,
    input wire        lmem_req_valid,
    input wire        lmem_req_ready,
    input wire [`VX_CFG_LMEM_LOG_SIZE-`CLOG2(LSU_WORD_SIZE)-`CLOG2(`VX_CFG_LMEM_NUM_BANKS)-1:0] lmem_req_addr,
    input wire [TCU_LMEM_TAG_W-1:0] lmem_req_tag,
    input wire        lmem_rsp_valid,
    input wire [`VX_CFG_LMEM_NUM_BANKS*`VX_CFG_XLEN-1:0] lmem_rsp_data,
    input wire [TCU_LMEM_TAG_W-1:0] lmem_rsp_tag
);
    integer fd = 0;
    initial begin
        fd = $fopen($sformatf("tcu_trace/%m.trc"), "w");
        if (fd != 0) begin
            $fwrite(fd, "# in reset dispatch_valid dispatch_uuid dispatch_wis dispatch_cta_id dispatch_sid dispatch_tmask",
                    " dispatch_PC dispatch_wb dispatch_wr_xregs dispatch_rd dispatch_bytesel dispatch_op_type",
                    " dispatch_fmt_s dispatch_fmt_d dispatch_step_m dispatch_step_n dispatch_step_k",
                    " dispatch_cd_nregs dispatch_a_from_smem dispatch_is_first_uop dispatch_is_last_uop",
                    " dispatch_rs1_data dispatch_rs2_data dispatch_rs3_data dispatch_sop dispatch_eop",
                    " commit_ready tcu_lmem_req_ready tcu_lmem_rsp_valid tcu_lmem_rsp_data tcu_lmem_rsp_tag",
                    " ; out dispatch_ready commit_valid commit_uuid@commit_valid commit_wid@commit_valid",
                    " commit_rd@commit_valid commit_wb@commit_valid commit_data@commit_valid",
                    " commit_sop@commit_valid commit_eop@commit_valid tcu_lmem_req_valid",
                    " tcu_lmem_req_addr@tcu_lmem_req_valid tcu_lmem_req_tag@tcu_lmem_req_valid\n");
        end
    end
    always @(posedge clk) begin
        if (fd != 0) begin
            $fwrite(fd, "%h %h %h %h %h %h %h %h %h %h %h %h %h %h %h %h %h %h %h %h %h %h %h %h %h %h %h %h %h %h %h %h",
                    reset, dispatch_valid, dispatch_data.uuid, dispatch_data.wis, dispatch_data.cta_id, dispatch_data.sid,
                    dispatch_data.tmask, dispatch_data.PC, dispatch_data.wb, dispatch_data.wr_xregs,
                    dispatch_data.rd, dispatch_data.bytesel, dispatch_data.op_type,
                    dispatch_data.op_args.tcu.fmt_s, dispatch_data.op_args.tcu.fmt_d,
                    dispatch_data.op_args.tcu.step_m, dispatch_data.op_args.tcu.step_n,
                    dispatch_data.op_args.tcu.step_k, dispatch_data.op_args.tcu.cd_nregs,
                    dispatch_data.op_args.tcu.a_from_smem, dispatch_data.op_args.tcu.is_first_uop,
                    dispatch_data.op_args.tcu.is_last_uop, dispatch_data.rs1_data, dispatch_data.rs2_data,
                    dispatch_data.rs3_data, dispatch_data.sop, dispatch_data.eop,
                    commit_ready, lmem_req_ready, lmem_rsp_valid, lmem_rsp_data, lmem_rsp_tag);
            $fwrite(fd, " %h %h %h %h %h %h %h %h %h %h %h %h\n",
                    dispatch_ready, commit_valid, commit_data.uuid, commit_data.wid, commit_data.rd,
                    commit_data.wb, commit_data.data, commit_data.sop, commit_data.eop,
                    lmem_req_valid, lmem_req_addr, lmem_req_tag);
        end
    end
endmodule

bind VX_tcu_unit tcu_port_tracer tr (
    .clk            (clk),
    .reset          (reset),
    .dispatch_valid (dispatch_if[0].valid),
    .dispatch_data  (dispatch_if[0].data),
    .dispatch_ready (dispatch_if[0].ready),
    .commit_valid   (commit_if[0].valid),
    .commit_data    (commit_if[0].data),
    .commit_ready   (commit_if[0].ready),
    .lmem_req_valid (tcu_lmem_if.req_valid),
    .lmem_req_ready (tcu_lmem_if.req_ready),
    .lmem_req_addr  (tcu_lmem_if.req_data.addr),
    .lmem_req_tag   (tcu_lmem_if.req_data.tag),
    .lmem_rsp_valid (tcu_lmem_if.rsp_valid),
    .lmem_rsp_data  (tcu_lmem_if.rsp_data.data),
    .lmem_rsp_tag   (tcu_lmem_if.rsp_data.tag)
);
