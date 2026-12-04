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

  def self.log(s)
    $stdout.puts("[trace] f#{Graphics.frame_count rescue '?'} #{s}")
    $stdout.flush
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
      sc.send(:define_method, m) do |*a, &b|
        NXTrace.log("#{label}.#{m}(#{NXTrace.args(a)})")
        send(orig, *a, &b)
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

class Bitmap
  alias_method :nx_trace_initialize, :initialize
  def initialize(*a)
    info = a[0].is_a?(String) ? " " + NXTrace.file_info(a[0]) : ""
    NXTrace.log("Bitmap.new(#{NXTrace.args(a)})" + info)
    NXTrace.maybe_detail(a[0])
    t = Process.clock_gettime(Process::CLOCK_MONOTONIC) rescue nil
    r = nx_trace_initialize(*a)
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
      # A frame over 100 ms: where the game was before and after it.
      now = (Process.clock_gettime(Process::CLOCK_MONOTONIC) rescue nil)
      here = NXTrace.where
      if now && @nx_trace_last && now - @nx_trace_last > 0.1
        NXTrace.log("slow: #{((now - @nx_trace_last) * 1000).round} ms between updates, from " +
                    (@nx_trace_where || []).join(" < ")[0, 250] + " to " + here.join(" < ")[0, 250])
      end
      @nx_trace_where = here
      @nx_trace_n = (@nx_trace_n || 0) + 1
      if @nx_trace_n % 20 == 0
        NXTrace.log("at " + here.join(" < ")[0, 300])
      end
      r = nx_trace_update(*a)
      @nx_trace_last = (Process.clock_gettime(Process::CLOCK_MONOTONIC) rescue nil)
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
        send(orig, *a)
      end
    end
  end
end
at_exit { NXTrace.log("game ending: #{$!.nil? ? 'no exception' : "#{$!.class}: #{$!.message}"[0, 300]}") }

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
