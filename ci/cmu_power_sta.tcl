# Analyze an existing mapped netlist; input paths and options come from the environment.
read_liberty $::env(LIB_TGT)
set_cmd_units -time ns -capacitance fF -voltage V -current mA -resistance kOhm -power mW -distance um
read_verilog $::env(NETLIST)
link_design $::env(TOP)
read_sdc $::env(SDC_FILE)
report_units
check_setup -verbose > $::env(RPT_DIR)/check_setup.rpt
report_worst_slack -digits 4 > $::env(RPT_DIR)/worst_slack.rpt
report_checks -path_delay max -digits 4 > $::env(RPT_DIR)/setup.rpt
if {[info exists ::env(SAIF_FILE)]} {
    read_saif -scope $::env(TOP) $::env(SAIF_FILE)
    report_activity_annotation > $::env(RPT_DIR)/annotated.rpt
    set fh [open $::env(RPT_DIR)/annotated.rpt r]
    set annotation [read $fh]
    close $fh
    if {![regexp {saif[[:space:]]+([0-9]+)} $annotation unused pins] || $pins < 1000} {
        puts stderr "FATAL: insufficient SAIF coverage; internal-net annotation is required"
        exit 1
    }
    report_power -digits 6 > $::env(RPT_DIR)/power.rpt
}
exit
