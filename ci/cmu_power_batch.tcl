# Require an internal-net-capable OpenSTA (the recorded run uses 3.2.0).
read_liberty $::env(LIB_TGT)
set_cmd_units -time ns -capacitance fF -voltage V -current mA -resistance kOhm -power mW -distance um
read_verilog $::env(NETLIST)
link_design $::env(TOP)
read_sdc $::env(SDC_FILE)
report_units
check_setup -verbose > $::env(RPT_DIR)/check_setup.rpt
report_worst_slack -digits 4 > $::env(RPT_DIR)/worst_slack.rpt
report_checks -path_delay max -digits 4 > $::env(RPT_DIR)/setup.rpt
set jobfile [open $::env(JOBS_FILE) r]
while {[gets $jobfile line] >= 0} {
    lassign [split $line "\t"] saif destination
    puts "POWER_JOB: $destination"
    flush stdout
    read_saif -scope $::env(TOP) $saif
    report_activity_annotation > $destination/annotation.rpt
    set fh [open $destination/annotation.rpt r]
    set annotation [read $fh]
    close $fh
    if {![regexp {saif[[:space:]]+([0-9]+)} $annotation unused pins] || $pins < 1000} {
        puts stderr "FATAL: insufficient internal SAIF annotation"
        exit 1
    }
    report_power -digits 6 > $destination/power.rpt
    set fh [open $destination/power.rpt r]
    set report [read $fh]
    close $fh
    if {[string first "did not converge" $report] >= 0} {
        puts stderr "FATAL: unconverged power propagation"
        exit 1
    }
}
close $jobfile
exit
