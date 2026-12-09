"""Prove every FP16 lane remains enabled in ordinary and doubled FEDP synthesis."""
import os
from pathlib import Path
import subprocess
import pytest


@pytest.mark.parametrize('doubled',[False,True])
def test_fp16_lane_mask_has_no_undefined_upper_lanes(tmp_path,doubled):
    sv2v=os.environ.get('SV2V_BIN')
    yosys=os.environ.get('YOSYS_BIN')
    if not sv2v or not yosys:
        pytest.skip('set SV2V_BIN and YOSYS_BIN to run the synthesis regression')
    source=Path(__file__).resolve().parent.parent
    build=Path.cwd()
    wrapper=tmp_path/'mask_top.sv'
    wrapper.write_text('''`include "VX_define.vh"
module mask_top import VX_tcu_pkg::*; (output wire [2*TCU_WG_FEDP_K-1:0] mask);
 VX_tcu_tfr_lane_mask #(.N(TCU_WG_FEDP_K)) dut (
  .vld_mask({TCU_MAX_INPUTS{1'b1}}), .fmt_s(TCU_FP16_ID), .lane_mask(mask));
endmodule
''')
    command=[sv2v,'-DVX_CFG_XLEN=32','-DVX_CFG_XLEN_32','-I'+str(build/'hw'),'-I'+str(source/'hw/rtl'),'-I'+str(source/'hw/rtl/libs'),
             '-I'+str(source/'hw/rtl/tcu'),'-DVX_CFG_EXT_TCU_ENABLE','-DVX_CFG_NUM_THREADS=8',
             '-DVX_CFG_NUM_WARPS=8','-DVX_CFG_ISSUE_WIDTH=1','-DVX_CFG_TCU_TYPE_TFR','-DSYNTHESIS','-DASIC']
    if doubled:command.append('-DVX_CFG_TCU_FEDP2K')
    command += [str(source/'hw/rtl/VX_gpu_pkg.sv'),str(source/'hw/rtl/tcu/VX_tcu_pkg.sv'),
                str(source/'hw/rtl/tcu/tfr/VX_tcu_tfr_lane_mask.sv'),str(wrapper)]
    translated=subprocess.run(command,capture_output=True,text=True)
    assert translated.returncode == 0,translated.stderr
    verilog=tmp_path/'mask.v';verilog.write_text(translated.stdout)
    script=f'read_verilog {verilog}; hierarchy -top mask_top; proc; flatten; opt; sat -enable_undef -prove mask -1 -verify'
    run=subprocess.run([yosys,'-Q','-T','-p',script],capture_output=True,text=True)
    assert 'Range select out of bounds' not in run.stdout,run.stdout[-4000:]
    assert run.returncode==0,run.stdout[-4000:]+run.stderr
