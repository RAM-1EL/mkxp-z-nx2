# nx_trace.rb: written by mkxp-z NX when sdmc:/mkxp/options.ini has
# "frontend_trace = on". Logs what the game does to sdmc:/mkxp/mkxp.log, to
# find where a crash happens. Never raises into the game.
module NXTrace
  # Games may redefine Kernel#caller (Xenoverse does): use Thread#backtrace.
  def self.where
    (::Thread.current.backtrace || [])[3, 3] || []
  rescue Exception => e
    ["(#{e.class})"]
  end

  # Size and first bytes of an image file, logged before it is decoded (a
  # crash while decoding leaves nothing else). PNG: width, height, bit depth,
  # color type and interlace from the IHDR chunk.
  def self.file_info(name)
    path = ["", ".png", ".gif", ".jpg", ".jpeg", ".bmp"].map { |e| name + e }.find { |p| File.file?(p) }
    return "not found as a plain file" unless path
    head = File.open(path, "rb") { |f| f.read(33) } || ""
    info = "#{path} #{File.size(path)} bytes, head #{head[0, 8].unpack1('H*')}"
    if head[1, 3] == "PNG" && head.size >= 29
      w, h = head[16, 8].unpack("NN")
      info += " PNG #{w}x#{h} depth #{head.getbyte(24)} color #{head.getbyte(25)} interlace #{head.getbyte(28)}"
    end
    info
  rescue Exception => e
    "file info failed: #{e.class}"
  end

  def self.now
    Process.clock_gettime(Process::CLOCK_MONOTONIC)
  rescue Exception
    nil
  end

  # Trace lines carry the seconds since the trace started ("t12.345").
  T0 = now || 0.0

  # "  took N ms" after a call that lasted at least min_ms.
  def self.took(what, t, min_ms)
    return unless t && (n = now)
    ms = ((n - t) * 1000).round(1)
    log("  #{what} took #{ms} ms") if ms >= min_ms
  rescue Exception
  end

  # Lines are kept in memory and written once per frame (Graphics.update)
  # or every 64 KB: each write to the SD card costs 2-4 ms, which made the
  # trace itself the biggest part of a menu opening. A native crash loses
  # at most the current frame's lines; the detailed mode writes each line.
  @buf = +""
  def self.log(s)
    t = now
    @buf << "[trace] f#{Graphics.frame_count rescue '?'}#{t ? format(' t%.3f', t - T0) : ''} #{s}\n"
    flush if @buf.bytesize > 65536 || detail?
  rescue Exception
  end

  def self.flush
    return if @buf.empty?
    $stdout.write(@buf)
    $stdout.flush
    @buf.clear
  rescue Exception
  end

  def self.args(a)
    a.map { |x| x.is_a?(String) || x.is_a?(Numeric) || x.nil? ? x.inspect : x.class.name }.join(", ")[0, 160]
  rescue Exception
    "?"
  end

  def self.wrap(mod, names, label)
    sc = mod.singleton_class
    names.each do |m|
      next unless mod.respond_to?(m)
      orig = "nx_trace_#{m}"
      next if sc.method_defined?(orig)
      sc.send(:alias_method, orig, m)
      last = nil
      sc.send(:define_method, m) do |*a, &b|
        # A setter called again with the same value (Pokemon Empyrean sets
        # Graphics.frame_rate on every frame) is logged once.
        line = "#{label}.#{m}(#{NXTrace.args(a)})"
        NXTrace.log(line) unless m.to_s.end_with?("=") && line == last
        last = line
        t = NXTrace.now
        r = send(orig, *a, &b)
        NXTrace.took("#{label}.#{m}", t, 20)
        r
      end
    end
  rescue Exception => e
    log("wrap #{label} failed: #{e}")
  end
end

module NXTrace
  # Detailed mode: once the game loads an image whose name contains
  # NX_TRACE_AFTER (frontend_trace_after in options.ini), every call into the
  # engine's classes is logged, to see the very last one before a crash.
  ENGINE = %w[Bitmap Sprite Viewport Plane Window Tilemap Graphics Audio Font Table].freeze
  @detail = nil

  def self.detail?
    !@detail.nil?
  end

  # In detailed mode, the arguments of the font and text calls too.
  def self.wrap_detail_args
    [[::Font, %i[name= size= bold= italic= outline= shadow=]], [::Bitmap, %i[text_size draw_text]]].each do |cls, names|
      names.each do |m|
        next unless cls.method_defined?(m)
        orig = "nx_trace_d_#{m}"
        next if cls.method_defined?(orig)
        cls.send(:alias_method, orig, m)
        label = cls.name
        cls.send(:define_method, m) do |*a, &b|
          NXTrace.log("#{label}##{m}(#{NXTrace.args(a)})") if NXTrace.detail?
          send(orig, *a, &b)
        end
      end
    end
  rescue Exception => e
    log("wrap_detail_args failed: #{e.class} #{e.message}")
  end

  def self.maybe_detail(name)
    after = defined?(::NX_TRACE_AFTER) ? ::NX_TRACE_AFTER : ""
    return if @detail || after.empty? || !name.is_a?(String) || !name.include?(after)
    log("detailed trace from here")
    @detail = TracePoint.new(:c_call) do |tp|
      owner = tp.defined_class
      owner = owner.attached_object if owner.respond_to?(:singleton_class?) && owner.singleton_class?
      oname = (owner.name rescue nil) || owner.to_s
      log("call #{oname}.#{tp.method_id}") if ENGINE.include?(oname)
    end
    @detail.enable
    wrap_detail_args
  rescue Exception => e
    log("detailed trace failed: #{e.class} #{e.message}")
  end
end

module NXTrace
  # Bitmaps created and disposed, for the perf line (leaks).
  @bmp_new = 0
  @bmp_gone = 0
  class << self
    attr_accessor :bmp_new, :bmp_gone
  end
end

class Bitmap
  alias_method :nx_trace_dispose, :dispose
  def dispose(*a)
    NXTrace.bmp_gone += 1 unless (disposed? rescue true)
    nx_trace_dispose(*a)
  end

  alias_method :nx_trace_initialize, :initialize
  def initialize(*a)
    # Empty bitmaps (window frames, text) are counted, not logged.
    if a[0].is_a?(String)
      NXTrace.log("Bitmap.new(#{NXTrace.args(a)}) " + NXTrace.file_info(a[0]))
    elsif NXTrace.detail?
      NXTrace.log("Bitmap.new(#{NXTrace.args(a)})")
    end
    NXTrace.maybe_detail(a[0])
    t = Process.clock_gettime(Process::CLOCK_MONOTONIC) rescue nil
    r = nx_trace_initialize(*a)
    NXTrace.bmp_new += 1
    if t && a[0].is_a?(String)
      ms = ((Process.clock_gettime(Process::CLOCK_MONOTONIC) - t) * 1000).round(1)
      NXTrace.log("  loaded in #{ms} ms") if ms >= 5
    end
    r
  end
end

NXTrace.wrap(Graphics, %i[transition freeze snap_to_bitmap resize_screen fadeout fadein frame_rate=], "Graphics")
NXTrace.wrap(Audio, %i[bgm_play bgs_play me_play se_play bgm_stop me_stop], "Audio")

module Graphics
  class << self
    alias_method :nx_trace_update, :update
    def update(*a)
      # Game logic over 2.5 frames (62 ms at 40 fps, 100 ms at most): where
      # the game was before and after it.
      now = (Process.clock_gettime(Process::CLOCK_MONOTONIC) rescue nil)
      here = NXTrace.where
      if now && @nx_trace_last && now - @nx_trace_last > NXTrace.slow_limit
        ms = ((now - @nx_trace_last) * 1000).round
        gcs = GC.count - (@nx_trace_gc || GC.count)
        NXTrace.log("slow: #{ms} ms between updates, from " +
                    (@nx_trace_where || []).join(" < ")[0, 250] + " to " + here.join(" < ")[0, 250])
        NXTrace.log("  gc: #{gcs} GCs, #{(GC.stat(:time) rescue 0) - (@nx_trace_gct || 0)} ms") if gcs > 0
        NXTrace.prof_report(ms)
      elsif now && @nx_trace_last && now - @nx_trace_last > 1.5 * NXTrace.slow_frame
        NXTrace.late_collect
      end
      NXTrace.prof_reset
      @nx_trace_where = here
      @nx_trace_n = (@nx_trace_n || 0) + 1
      if @nx_trace_n % 20 == 0
        NXTrace.log("at " + here.join(" < ")[0, 300])
      end
      r = nx_trace_update(*a)
      @nx_trace_last = (Process.clock_gettime(Process::CLOCK_MONOTONIC) rescue nil)
      @nx_trace_gc = GC.count
      @nx_trace_gct = (GC.stat(:time) rescue 0)
      NXTrace.perf_frame(now, @nx_trace_last)
      NXTrace.flush
      r
    end
  end
end

# Why the game ends: exit calls, $scene set to nil, and the exception if any.
module Kernel
  %i[exit exit! abort].each do |m|
    orig = "nx_trace_#{m}"
    next if private_method_defined?(orig) || method_defined?(orig)
    alias_method orig, m
    define_method(m) do |*a|
      NXTrace.log("#{m}(#{NXTrace.args(a)}) called from " + (::Thread.current.backtrace || [])[1, 6].to_a.join(" < ")[0, 500])
      NXTrace.flush
      send(orig, *a)
    end
    private m
    module_function m rescue nil
  end
end
begin
  trace_var(:$scene) do |v|
    NXTrace.log("$scene = nil from " + (::Thread.current.backtrace || [])[1, 6].to_a.join(" < ")[0, 500]) if v.nil?
  end
rescue Exception => e
  NXTrace.log("trace_var failed: #{e.class}")
end
# How the game's main loop ends. The watched methods are wrapped as the game
# defines them (each redefinition again). Loud ones log entering and leaving;
# quiet ones (called each frame) log only a leave that is neither a return
# nor an exception, which only throw, break or the engine itself can cause.
module NXTrace
  WATCH_LOUD = {
    "Object" => %i[mainFunction mainFunctionDebug load_scripts_from_folder pbCallTitle],
    "Scene_Map" => %i[main transfer_player autofade disposeSpritesets createSpritesets],
  }
  WATCH_QUIET = {
    "Scene_Map" => %i[update updateSpritesets],
    "Game_Player" => %i[update moveto straighten center],
    "Interpreter" => %i[update execute_command],
    "Spriteset_Map" => %i[initialize update dispose],
    # The steps of Scene_Map#transfer_player (Pokémon Essentials).
    "Object" => %i[pbBridgeOff pbResetBridgePriorities pbLoadRxData pbGetTimeNow pbBGMFade],
    "PokemonMapFactory" => %i[setup setMapChanging setMapChanged],
    "Game_Map" => %i[update setup autoplay],
  }
  @watch_busy = false
  @watch_n = 0

  # The guard sits outside watch(): its ensure must not clear the flag on
  # the nested calls that alias_method and define_method make.
  def self.maybe_watch(mod, name)
    return if @watch_busy || !mod.is_a?(Class)
    watch(mod, name)
  end

  def self.watch(mod, name)
    cname = mod.name
    quiet = WATCH_QUIET[cname]&.include?(name)
    return unless quiet || WATCH_LOUD[cname]&.include?(name)
    @watch_busy = true
    @watch_n += 1
    orig = :"nx_watch_#{name}_#{@watch_n}"
    was_private = mod.private_method_defined?(name)
    mod.send(:alias_method, orig, name)
    label = "#{cname}##{name}"
    mod.send(:define_method, name) do |*a, &b|
      NXTrace.log("enter #{label}") unless quiet
      state = :unwound
      begin
        r = send(orig, *a, &b)
        state = :returned
        r
      rescue Exception => e
        state = e
        raise
      ensure
        if state == :unwound
          NXTrace.log("leave #{label}: unwound without exception (throw, break or engine); from " + (::Thread.current.backtrace || [])[2, 8].to_a.join(" < ")[0, 800])
        elsif !quiet
          NXTrace.log("leave #{label}: #{state == :returned ? 'returned' : "#{state.class}: #{state.message.to_s[0, 200]}"}")
        end
      end
    end
    mod.send(:private, name) if was_private
    NXTrace.log("watching #{label}")
  rescue Exception => e
    NXTrace.log("watch #{cname}##{name} failed: #{e.class}: #{e.message}")
  ensure
    @watch_busy = false
  end
end
# GC.start runs the finalizers right away (Essentials calls it on each map
# transfer): log around it.
module GC
  class << self
    unless method_defined?(:nx_trace_start)
      alias_method :nx_trace_start, :start
      def start(*a, **k)
        NXTrace.log("GC.start begin (#{GC.count} GCs so far)")
        done = false
        begin
          r = nx_trace_start(*a, **k)
          done = true
          r
        ensure
          NXTrace.log(done ? "GC.start end" : "GC.start left abnormally: #{$!.inspect[0, 200]}")
        end
      end
    end
  end
end
class Module
  alias_method :nx_trace_method_added, :method_added
  private :nx_trace_method_added
  def method_added(name)
    nx_trace_method_added(name)
    NXTrace.maybe_watch(self, name)
  end
  private :method_added
end

# Every exception raised, rescued or not: the engine ends the game quietly
# on SystemExit, and a game can rescue an error and stop its main loop.
# Each class and place is logged once, SystemExit always with its backtrace.
begin
  nx_raise_seen = {}
  nx_raise_count = 0
  TracePoint.new(:raise) do |tp|
    begin
      e = tp.raised_exception
      key = "#{e.class}@#{tp.path}:#{tp.lineno}"
      full = e.is_a?(SystemExit) || e.is_a?(SignalException)
      next if !full && (nx_raise_seen[key] || nx_raise_count >= 400)
      nx_raise_seen[key] = true
      nx_raise_count += 1
      bt = full ? " backtrace: " + (e.backtrace || []).first(12).join(" < ")[0, 1500] : ""
      NXTrace.log("raise #{e.class}: #{e.message.to_s[0, 200]} at #{tp.path}:#{tp.lineno}#{bt}")
    rescue Exception
    end
  end.enable
rescue Exception => e
  NXTrace.log("raise trace failed: #{e.class}")
end
module Process
  class << self
    %i[exit exit! abort].each do |m|
      orig = "nx_trace_#{m}"
      next if method_defined?(orig) || !method_defined?(m)
      alias_method orig, m
      define_method(m) do |*a|
        NXTrace.log("Process.#{m}(#{NXTrace.args(a)}) called from " + (::Thread.current.backtrace || [])[1, 6].to_a.join(" < ")[0, 500])
        NXTrace.flush
        send(orig, *a)
      end
    end
  end
end
at_exit do
  NXTrace.log("game ending: #{$!.nil? ? 'no exception' : "#{$!.class}: #{$!.message}"[0, 300]}")
  NXTrace.flush
end

# Each font name the game asks for, once, and whether the engine has it
# (missing fonts fall back to the built-in one, or show nothing).
class Font
  @nx_trace_seen = {}
  def self.nx_trace_note(v, how)
    key = v.inspect
    return if @nx_trace_seen[key]
    @nx_trace_seen[key] = true
    names = v.is_a?(Array) ? v : [v]
    have = names.map { |n| "#{n.inspect}=#{(Font.exist?(n) rescue '?') ? 'found' : 'MISSING'}" }.join(", ")
    NXTrace.log("font #{how}: #{have}")
  rescue Exception => e
    NXTrace.log("font note failed: #{e.class}")
  end

  if method_defined?(:name=)
    alias_method :nx_trace_name_set, :name=
    def name=(v)
      Font.nx_trace_note(v, "name")
      nx_trace_name_set(v)
    end
  end
  class << self
    if method_defined?(:default_name=)
      alias_method :nx_trace_default_name_set, :default_name=
      def default_name=(v)
        Font.nx_trace_note(v, "default_name")
        nx_trace_default_name_set(v)
      end
    end
  end
end

NXTrace.log("trace on")
begin
  fonts = Dir.glob("Fonts/*").map { |f| "#{File.basename(f)} (#{File.size(f)})" }
  NXTrace.log("game fonts: #{fonts.empty? ? 'none' : fonts.join(', ')}; default #{Font.default_name.inspect rescue '?'} size #{Font.default_size rescue '?'}")
rescue Exception => e
  NXTrace.log("font list failed: #{e.class}")
end

# Every 10 s: frames per second against the game's frame rate, the longest
# frame, GCs, live Ruby objects and process memory (NX2.memory), for
# switch/tools/nx2-logscan.py (FPS drops, leaks over a long session).
module NXTrace
  PERF_WINDOW = 10.0

  # One frame at the game's rate, and the "slow:" threshold: 2.5 frames,
  # 100 ms at most.
  def self.slow_frame
    1.0 / [((Graphics.frame_rate rescue 40) || 40).to_f, 1.0].max
  end

  def self.slow_limit
    [2.5 * slow_frame, 0.1].min
  end
  @perf_t0 = nil

  def self.perf_frame(before, after)
    return unless before && after
    if @perf_t0.nil?
      @perf_t0 = after
      @perf_n = 0
      @perf_worst = 0.0
      @perf_gc = GC.count
      return
    end
    @perf_n += 1
    d = after - (@perf_prev || before)
    @perf_worst = d if d > @perf_worst
    # Late frames (over 1.5 frames: one frame shown twice) and hitches (over
    # 2.5 frames). Each hitch is logged with its split: logic (the game's
    # Ruby, detailed by "slow:" above) or Graphics.update (drawing, texture
    # uploads, the swap), which "slow:" cannot see.
    frame = slow_frame
    if d > 1.5 * frame
      @perf_late = (@perf_late || 0) + 1
      if before - (@perf_prev || before) >= after - before
        @perf_late_logic = (@perf_late_logic || 0) + 1
      else
        @perf_late_upd = (@perf_late_upd || 0) + 1
      end
      if d > 2.5 * frame
        @perf_hitch = (@perf_hitch || 0) + 1
        if @perf_hitch <= 20
          log(format("hitch: %d ms (logic %d ms, Graphics.update %d ms)", (d * 1000).round,
                     ((before - (@perf_prev || before)) * 1000).round, ((after - before) * 1000).round))
        end
      end
    end
    # Where frame time goes: the game's Ruby code between two updates
    # (logic), and Graphics.update itself (draw, then the frame limiter's
    # wait and the buffer swap, from NX2.frame_stats).
    @perf_logic = (@perf_logic || 0.0) + (before - (@perf_prev || before))
    @perf_upd = (@perf_upd || 0.0) + (after - before)
    @perf_prev = after
    span = after - @perf_t0
    return if span < PERF_WINDOW
    perf_split
    mem = (NX2.memory rescue nil)
    mb = mem ? format(" mem %.1f/%.1f MB", mem[0] / 1048576.0, mem[1] / 1048576.0) : ""
    gc = GC.count
    log(format("perf: fps %.1f target %s worst %d ms late %d hitches %d gc +%d heap %d%s bitmaps %d live (+%d -%d)",
               @perf_n / span, (Graphics.frame_rate rescue "?"), (@perf_worst * 1000).round,
               @perf_late || 0, @perf_hitch || 0,
               gc - @perf_gc, (GC.stat(:heap_live_slots) rescue 0), mb,
               bmp_new - bmp_gone, bmp_new - (@perf_bn || 0), bmp_gone - (@perf_bg || 0)))
    @perf_bn = bmp_new
    @perf_bg = bmp_gone
    late_report(@perf_late_logic || 0, @perf_late_upd || 0)
    @perf_late_logic = 0
    @perf_late_upd = 0
    @perf_late = 0
    @perf_hitch = 0
    @perf_t0 = after
    @perf_n = 0
    @perf_worst = 0.0
    @perf_gc = gc
  rescue Exception => e
    log("perf failed: #{e.class}")
    @perf_t0 = nil
  end
end

# Per 10 s window: average ms per frame in the game's logic, in drawing,
# in the frame limiter's wait and in the swap. Logic high: the game's Ruby
# code is the limit; draw or swap high: the GPU. (A sampling profiler can't
# work here: ruby-nx's threads are fibers on the game's own thread, which
# only ever see their own stack.)
module NXTrace
  @fs_prev = nil

  def self.perf_split
    n = [@perf_n, 1].max
    fs = (NX2.frame_stats rescue nil)
    wait = swap = 0.0
    if fs && @fs_prev
      wait = (fs[0] - @fs_prev[0]) / 1000.0 / n
      swap = (fs[1] - @fs_prev[1]) / 1000.0 / n
    end
    @fs_prev = fs
    upd = (@perf_upd || 0.0) * 1000 / n
    log(format("  per frame: logic %.1f ms, draw %.1f ms, wait %.1f ms, swap %.1f ms",
               (@perf_logic || 0.0) * 1000 / n, [upd - wait - swap, 0].max, wait, swap))
    @perf_logic = 0.0
    @perf_upd = 0.0
  rescue Exception => e
    log("perf split failed: #{e.class}")
  end
end

# Slow reads: a File.open block, load_data or Marshal.load lasting 50/20/20 ms
# or more (Xenoverse's items.dat block took 3.5 s before nx_gamefs.c served
# seeks back from memory).
class << File
  unless method_defined?(:nx_trace_open)
    alias_method :nx_trace_open, :open
    def open(*a, &b)
      return nx_trace_open(*a, &b) unless b
      t = NXTrace.now
      r = nx_trace_open(*a, &b)
      NXTrace.took("File.open(#{NXTrace.args(a[0, 2])}) block", t, 50)
      r
    end
    ruby2_keywords(:open) if respond_to?(:ruby2_keywords, true)
  end
end
module Kernel
  if private_method_defined?(:load_data) || method_defined?(:load_data)
    alias_method :nx_trace_load_data, :load_data
    def load_data(*a)
      t = NXTrace.now
      r = nx_trace_load_data(*a)
      NXTrace.took("load_data(#{NXTrace.args(a)})", t, 20)
      r
    end
    private :load_data
  end
end
module Marshal
  class << self
    unless method_defined?(:nx_trace_load)
      alias_method :nx_trace_load, :load
      def load(src, *a, &b)
        t = NXTrace.now
        r = nx_trace_load(src, *a, &b)
        what = src.respond_to?(:path) ? (src.path rescue "IO") : "#{src.class} #{src.respond_to?(:bytesize) ? src.bytesize : '?'} bytes"
        NXTrace.took("Marshal.load(#{what})", t, 20)
        r
      end
      ruby2_keywords(:load) if respond_to?(:ruby2_keywords, true)
    end
  end
end

# Where a slow frame goes: time and calls per engine method, logged with the
# "slow:" line as "  in: Bitmap#blt 412x 230 ms, ...". Covers the engine
# calls that build windows and menus (create, blit, text) and file loads.
module NXTrace
  @prof = Hash.new { |h, k| h[k] = [0, 0.0] }
  @prof_depth = 0
  class << self
    attr_reader :prof
  end

  def self.prof_add(key, t)
    return unless t && (n = now)
    e = @prof[key]
    e[0] += 1
    e[1] += n - t
  end

  # Nested calls (blt inside draw_text...) count in their outer call only.
  def self.timed(key)
    return yield if @prof_depth > 0
    @prof_depth += 1
    t = now
    begin
      yield
    ensure
      @prof_depth -= 1
      prof_add(key, t)
    end
  end

  # Texture pool since the last call: "pool 90 hits 5 new (12 ms) clear 30 ms".
  def self.pool_delta
    st = (NX2.texpool_stats rescue nil)
    return "" unless st
    prev = @pool_prev || st
    @pool_prev = st
    d = st.zip(prev).map { |a, b| a - b }
    return "" if d[0] + d[1] == 0
    format("; pool %d hits %d new (%d ms) clear %d ms", d[0], d[1], d[2] / 1000, d[3] / 1000)
  rescue Exception
    ""
  end

  # Profile mode (an empty file sdmc:/mkxp/profile, with trace on): the
  # game's own Ruby methods are timed too, and each slow frame lists the 10
  # that took the most time themselves (callees excluded). It slows the game
  # (a hook on every Ruby call, and YJIT stops compiling): compare the
  # methods with each other, not the totals with a normal run.
  @rprof = Hash.new(0.0)
  @rstack = []
  def self.start_ruby_profile
    clock = Process::CLOCK_MONOTONIC
    stack = @rstack
    acc = @rprof
    @rprof_tp = TracePoint.new(:call, :return) do |tp|
      t = Process.clock_gettime(clock)
      if tp.event == :call
        stack << [t, 0.0]
      elsif (top = stack.pop)
        total = t - top[0]
        cls = tp.defined_class
        cls = cls.attached_object if cls.respond_to?(:singleton_class?) && cls.singleton_class? rescue cls
        acc["#{(cls.name rescue nil) || '?'}##{tp.method_id}"] += total - top[1]
        stack.last[1] += total if stack.last
      end
    end
    @rprof_tp.enable
    log("ruby profile on (slower, YJIT off for traced code)")
  rescue Exception => e
    log("ruby profile failed: #{e.class} #{e.message}")
  end

  def self.prof_report(frame_ms)
    pool = pool_delta
    unless @rprof.empty?
      top = @rprof.sort_by { |_, v| -v }.first(10)
      log("  ruby: " + top.map { |k, v| "#{k} #{(v * 1000).round} ms" }.join(", "))
    end
    top = @prof.sort_by { |_, v| -v[1] }.first(8)
    total = @prof.sum { |_, v| v[1] } * 1000
    parts = top.map { |k, v| "#{k} #{v[0]}x #{(v[1] * 1000).round} ms" }
    log("  in: #{parts.join(', ')}; measured #{total.round} of #{frame_ms} ms#{pool}") unless parts.empty?
  rescue Exception
  end

  # Frames late by 1.5 to 2.5 frames (below "slow:"): their engine calls
  # and, in profile mode, Ruby methods, summed over the 10 s window and
  # logged with the perf line ("late: ..."), to see what one-frame stutters
  # have in common.
  @late_prof = Hash.new { |h, k| h[k] = [0, 0.0] }
  @late_rprof = Hash.new(0.0)
  @late_n = 0

  def self.late_collect
    @late_n += 1
    @prof.each { |k, v| e = @late_prof[k]; e[0] += v[0]; e[1] += v[1] }
    @rprof.each { |k, v| @late_rprof[k] += v }
  rescue Exception
  end

  def self.late_report(logic_n, upd_n)
    return if logic_n + upd_n == 0
    log("late: #{logic_n} in game logic, #{upd_n} in Graphics.update")
    unless @late_prof.empty?
      top = @late_prof.sort_by { |_, v| -v[1] }.first(8)
      log("  late in (#{@late_n} frames): " + top.map { |k, v| "#{k} #{v[0]}x #{(v[1] * 1000).round} ms" }.join(", "))
    end
    unless @late_rprof.empty?
      top = @late_rprof.sort_by { |_, v| -v }.first(12)
      log("  late ruby: " + top.map { |k, v| "#{k} #{(v * 1000).round} ms" }.join(", "))
    end
  rescue Exception
  ensure
    @late_prof.clear
    @late_rprof.clear
    @late_n = 0
  end

  def self.prof_reset
    pool_delta if @prof.any? { |k, _| k.start_with?("Bitmap") }
    @prof.clear
    @rprof.clear
  end

  def self.prof_wrap(cls, names, singleton = false)
    target = singleton ? cls.singleton_class : cls
    label = singleton ? "#{cls.name}." : "#{cls.name}#"
    names.each do |m|
      next unless target.method_defined?(m) || target.private_method_defined?(m)
      orig = :"nx_prof_#{m.to_s.sub('=', '_set').sub('?', '_q')}"
      next if target.method_defined?(orig) || target.private_method_defined?(orig)
      priv = target.private_method_defined?(m)
      target.send(:alias_method, orig, m)
      key = "#{label}#{m}"
      target.send(:define_method, m) do |*a, &b|
        NXTrace.timed(key) { send(orig, *a, &b) }
      end
      target.send(:ruby2_keywords, m) rescue nil
      target.send(:private, m) if priv
    end
  rescue Exception => e
    log("prof_wrap #{cls} failed: #{e.class} #{e.message}")
  end
end

NXTrace.prof_wrap(Bitmap, %i[initialize dispose blt stretch_blt fill_rect gradient_fill_rect clear clear_rect
                             draw_text text_size get_pixel set_pixel hue_change blur radial_blur dup clone
                             font=])
NXTrace.prof_wrap(Sprite, %i[initialize dispose bitmap= update])
NXTrace.prof_wrap(Window, %i[initialize dispose update windowskin= contents=]) if defined?(Window)
NXTrace.prof_wrap(Viewport, %i[initialize dispose])
NXTrace.prof_wrap(Tilemap, %i[initialize dispose update]) if defined?(Tilemap)
NXTrace.prof_wrap(Plane, %i[initialize dispose]) if defined?(Plane)
NXTrace.prof_wrap(Marshal, %i[load dump], true)
NXTrace.prof_wrap(File, %i[open read binread exist? file? directory?], true)
NXTrace.prof_wrap(Dir, %i[glob entries [] exist?], true)
NXTrace.prof_wrap(Kernel, %i[load_data save_data])
NXTrace.prof_wrap(Audio, %i[bgm_play bgs_play me_play se_play], true)
NXTrace.prof_wrap(Graphics, %i[transition freeze snap_to_bitmap], true)
module GC
  class << self
    unless method_defined?(:nx_prof_gc_start)
      alias_method :nx_prof_gc_start, :start
      def start(*a, **k)
        NXTrace.timed("GC.start") { nx_prof_gc_start(*a, **k) }
      end
    end
  end
end
NXTrace.start_ruby_profile if (File.exist?("sdmc:/mkxp/profile") rescue false)
