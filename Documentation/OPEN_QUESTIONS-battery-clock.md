# Open questions: the Galaxy S10's battery and clock

For `drivers/board/s10_battery.c` and `drivers/board/s10_rtc.c`. The registers were right on the phone under the old iOS port;
nothing here has run under this kernel.

- **Temperature.** Samsung's kernel measures the battery with a thermistor on the SoC's ADC and writes the result into the gauge.
  The gauge's own figure is only handed on when its CONFIG says that it measures by itself (Ten without Tex: the MAX17042's
  data sheet, assumed for the MAX77705). Otherwise iOS is told no temperature, and nothing watches the cell while it charges.
  The log has both registers.
- **On a cable counts as charging**, also when a computer's port gives less than the phone draws: the level can then go down
  with the bolt shown. The old port did this against iOS's cable chime, which played at every change.
- **How old the clock's time is.** Whether S-Boot copies the clock into its registers at each boot is not known. If not, the time
  is that of an older copy. Samsung's driver, and the old port, write one bit (RUDR) of the update register before each reading;
  this driver writes nothing to the PMIC. The log's `s10_rtc:` line against the real time tells.
- **The clock is never set.** A phone whose PMIC lost its power says 2000 until Android has set it: refused, and the calendar
  then starts at the kernel's build, as before.
