# Ruby library parts missing from ruby-nx

ruby-nx links some extensions statically (`--with-ext`), C part only. For
`pathname` and `monitor` the C part takes the library's name, so
`require 'pathname'` loads it without the Ruby half (`Pathname#parent`,
`MonitorMixin`...), which Ruby normally installs as a .rb file.

These two files come unchanged from Ruby 3.3 (`ext/pathname/lib/pathname.rb`,
`ext/monitor/lib/monitor.rb`, Ruby license, see Ruby's COPYING / BSDL). The
NRO embeds them, writes them to `sdmc:/mkxp/system/nx2/stdlib/`, and
nx_compat.rb loads one after the C part when a game requires it.
