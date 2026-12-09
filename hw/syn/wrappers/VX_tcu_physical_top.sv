`include "VX_define.vh"

`ifdef VX_CFG_TCU_WGMMA_ENABLE
// Preserve the complete dispatch payload so synthesis cannot specialize it.
module VX_tcu_physical_top import VX_gpu_pkg::*; (
    input wire clk,
    input wire reset,
    input wire dispatch_valid,
    output wire dispatch_ready,
    input dispatch_t dispatch_data,
    output wire commit_valid,
    input wire commit_ready,
    output commit_t commit_data,
    output wire tcu_lmem_req_valid,
    input wire tcu_lmem_req_ready,
    output wire [`VX_CFG_LMEM_LOG_SIZE-`CLOG2(LSU_WORD_SIZE)-`CLOG2(`VX_CFG_LMEM_NUM_BANKS)-1:0] tcu_lmem_req_addr,
    input wire tcu_lmem_rsp_valid,
    input wire [`VX_CFG_LMEM_NUM_BANKS*`VX_CFG_XLEN-1:0] tcu_lmem_rsp_data
);
    VX_dispatch_if dispatch_if[1]();
    VX_commit_if commit_if[1]();
    VX_mem_bus_if #(
        .DATA_SIZE(`VX_CFG_LMEM_NUM_BANKS * (`VX_CFG_XLEN / 8)),
        .TAG_WIDTH(UUID_WIDTH),
        .ADDR_WIDTH(`VX_CFG_LMEM_LOG_SIZE - `CLOG2(LSU_WORD_SIZE) - `CLOG2(`VX_CFG_LMEM_NUM_BANKS))
    ) tcu_lmem_if();
    assign dispatch_if[0].valid = dispatch_valid;
    assign dispatch_if[0].data = dispatch_data;
    assign dispatch_ready = dispatch_if[0].ready;
    assign commit_valid = commit_if[0].valid;
    assign commit_data = commit_if[0].data;
    assign commit_if[0].ready = commit_ready;
    assign tcu_lmem_req_valid = tcu_lmem_if.req_valid;
    assign tcu_lmem_req_addr = tcu_lmem_if.req_data.addr;
    assign tcu_lmem_if.req_ready = tcu_lmem_req_ready;
    assign tcu_lmem_if.rsp_valid = tcu_lmem_rsp_valid;
    assign tcu_lmem_if.rsp_data.data = tcu_lmem_rsp_data;
    assign tcu_lmem_if.rsp_data.tag = '0;
    VX_tcu_unit #(.INSTANCE_ID("tcu_physical")) tcu_unit (
        .clk(clk), .reset(reset), .dispatch_if(dispatch_if),
        .commit_if(commit_if), .tcu_lmem_if(tcu_lmem_if)
    );
endmodule
`endif
