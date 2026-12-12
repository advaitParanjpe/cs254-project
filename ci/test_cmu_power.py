"""Measurement validity checks independent of the long simulation sweeps."""
import json
from pathlib import Path
import pytest

from cmu_power_activity import memory_counts, check_cmu_counts
from cmu_power_memory import bank_energy, GEOMETRIES, parse_cost
from cmu_power_saif import extract
from cmu_power_prepare import prepare, graph_signature
from cmu_power_analyze import parse_power


def test_power_units_and_nonconvergence_are_not_silently_accepted():
    report = 'Power (Watts)\nTotal 1e-3 2e-3 3e-3 6e-3 100.0%\n'
    assert parse_power(report)['total_mw'] == 6
    for invalid in [report.replace('(Watts)', '(mW)'), 'did not converge\n'+report,
                    report.replace('6e-3', '7e-3')]:
        with pytest.raises(ValueError):
            parse_power(invalid)


def test_register_mapping_preserves_connectivity_and_q_polarity():
    before = {'modules': {'dut': {'cells': {
        'ff0': {'type':'$_DFF_P_', 'connections':{'Q':[3]}},
        'ff1': {'type':'$_DFF_P_', 'connections':{'Q':[4]}},
    }, 'netnames': {'state':{'bits':[3,4]}}}}}
    after = {'modules': {'dut': {'ports':{}, 'attributes':{}, 'cells': {
        'ff0': {'type':'DFFHQNx1_ASAP7_75t_R', 'connections':{'CLK':[2],'D':[5],'QN':[6]}},
        'ff1': {'type':'DFFHQx4_ASAP7_75t_R', 'connections':{'CLK':[2],'D':[7],'Q':[8]}},
    }, 'netnames': {}}}}
    signature=graph_signature(after)
    aliases, counts=prepare(before,after)
    assert graph_signature(after) == signature
    assert counts['dut'] == dict(registers=2,mapped=2,named=2)
    assert aliases['dut']['state[0]'][0]['inverted'] is True
    assert aliases['dut']['state[1]'][0]['inverted'] is False
    assert after['modules']['dut']['netnames']['__power_q_000001']['bits'] == [6]


def test_memory_parser_rejects_duplicate_and_missing_banks():
    with pytest.raises(ValueError):
        memory_counts('PASSED')
    row = 'POWER_RAM: TOP.mem.power_monitor width=32 depth=64 dual=1 out_reg=1 raddr_reg=0 lutram=0 reads=1 writes=2 written_bits=64\n'
    assert memory_counts(row)[0]['writes'] == 2
    with pytest.raises(ValueError):
        memory_counts(row * 2)


def test_cmu_access_invariants_detect_missing_and_extra_ops():
    banks = [dict(path=f'TOP.engine.datapath.spad.g_bank[{i}].mem', reads=136) for i in range(4)]
    banks += [dict(path='TOP.engine.datapath.acc.mem', reads=32, writes=32)]
    check_cmu_counts(banks, 1, 64)
    banks[-1]['writes'] += 1
    with pytest.raises(ValueError):
        check_cmu_counts(banks, 1, 64)


def test_combined_epilogue_counts_require_local_conversion_and_no_duplicate_dxa():
    banks = [dict(path=f'TOP.engine.datapath.spad.g_bank[{i}].mem', reads=136, writes=130)
             for i in range(4)]
    banks += [dict(path='TOP.engine.datapath.acc.mem', reads=36, writes=32)]
    check_cmu_counts(banks, 1, 64, epilogue=True)
    banks[-1]['reads'] = 32
    with pytest.raises(ValueError):
        check_cmu_counts(banks, 1, 64, epilogue=True)
    banks[-1]['reads'] = 36
    banks[0]['writes'] += 4
    with pytest.raises(ValueError):
        check_cmu_counts(banks, 1, 64, epilogue=True)


def test_memory_energy_units_and_masked_write_policy():
    costs = {key: dict(read_nj=2,write_nj=3,leakage_mw=4,gate_leakage_mw=1) for key in GEOMETRIES}
    banks = [dict(path='TOP.gpr_ram',width=256,depth=64,reads=7,writes=11,written_bits=1)]
    result = bank_energy(banks,costs,13)['gpr']
    assert result['access_nj'] == 47
    assert result['leakage_nj'] == 65
    banks[0]['depth'] = 128
    with pytest.raises(ValueError):
        bank_energy(banks,costs,13)


def test_cacti_missing_values_rejected():
    with pytest.raises(ValueError):
        parse_cost('Total dynamic read energy per access (nJ): 1')


def test_saif_flat_hierarchy_time_and_coverage(tmp_path):
    netlist = tmp_path/'mapped.v'
    netlist.write_text('''module wrapper(clk);
  input clk;
  wire \\dut.valid ;
  PE \\dut.g_row[0].pe  (
  );
endmodule
module PE(a);
  input [1:0] a;
endmodule
''')
    saif = tmp_path/'raw.saif'
    saif.write_text('''(SAIFILE
(DURATION 10)
 (INSTANCE TOP
  (INSTANCE dut
   (NET
    (clk (T0 5) (T1 5) (TZ 0) (TX 0) (TB 0) (TC 9))
    (valid (T0 6) (T1 4) (TZ 0) (TX 0) (TB 0) (TC 2))
   )
   (INSTANCE g_row[0]
    (INSTANCE pe
     (NET
      (a\\[0\\] (T0 8) (T1 2) (TZ 0) (TX 0) (TB 0) (TC 2))
      (removed (T0 10) (T1 0) (TZ 0) (TX 0) (TB 0) (TC 0))
     )
    )
   )
  )
 )
)
''')
    output = tmp_path/'matched.saif'
    info = extract(saif,netlist,'dut','wrapper','dut',500,output)
    assert info['matched_bits'] == 3
    assert info['mapped_instances'] == 1
    assert info['duration_fs'] == 10_000_000
    assert '(INSTANCE dut.g_row[0].pe' in output.read_text()
    assert 'removed' not in output.read_text()
    assert '(a[0] (T0 8000000) (T1 2000000)' in output.read_text()
    with pytest.raises(ValueError):
        extract(saif,netlist,'missing','wrapper','dut',500,output)
    saif.write_text(saif.read_text().replace('(T0 8)', '(T0 9)'))
    with pytest.raises(ValueError):
        extract(saif,netlist,'dut','wrapper','dut',500,output)


def test_fifo_ram_alias_preserves_word_and_bit_indices():
    from cmu_power_prepare import simulation_ram_alias
    root='cmu.queue.dp_ram'
    synth=root+'.g_no_asic.g_sync.genblk1.g_auto.g_write_first.g_no_wren.'
    assert simulation_ram_alias(synth+'ram[3][537]') == root+'.ram[3][537]'
    assert simulation_ram_alias(synth+'raddr_r[1]') == root+'.g_sync.g_write_first.raddr_r[1]'
    assert simulation_ram_alias(synth.replace('g_write_first','g_read_first')+'ram[3][537]') is None
    assert simulation_ram_alias(synth.replace('g_no_wren','g_wren')+'ram[3][537]') is None


def test_saif_register_inversion_keeps_transition_count(tmp_path):
    net=tmp_path/'dut.v'
    net.write_text('module dut(clk);\n input clk;\n wire __power_q_000001;\nendmodule\n')
    aliases=tmp_path/'registers.json'
    aliases.write_text(json.dumps({'aliases':{'dut':{'state':[{'wire':'__power_q_000001','inverted':True}]}}}))
    source=tmp_path/'source.saif'
    source.write_text('(SAIFILE\n(DURATION 10)\n (INSTANCE dut\n  (NET\n   (state (T0 7) (T1 3) (TZ 0) (TX 0) (TB 0) (TC 4))\n  )\n )\n)\n')
    output=tmp_path/'mapped.saif'
    info=extract(source,net,'dut','dut','',400,output,register_map=aliases)
    assert info['register_bits'] == 1
    assert info['missing_registers'] == {}
    assert '(__power_q_000001 (T0 3750000) (T1 8750000) (TZ 0) (TX 0) (TB 0) (TC 4))' in output.read_text()


def test_elastic_buffer_alias_is_limited_to_the_elaborated_branch():
    from cmu_power_prepare import simulation_buffer_alias
    root = 'tcu_unit.lane_dispatch.g_blocks[0].buf_out'
    name = root + '.genblk1.genblk1.g_eb2.stream_buffer.g_buffer.buffer_r[853]'
    assert simulation_buffer_alias(name) == root + '.g_eb2.stream_buffer.g_buffer.buffer_r[853]'
    assert simulation_buffer_alias(name.replace('g_eb2', 'g_eb3')) is None


def test_area_includes_hierarchical_children_and_accepts_flat_top():
    from cmu_physical_report import mapped_area
    report = "Chip area for module '\\root': 14.0\nChip area for module '\\child': 3.0\nChip area for top module '\\root': 20.0\n"
    assert mapped_area(report, 'root') == 20
    assert mapped_area("Chip area for module '\\flat': 17.0\n", 'flat') == 17
