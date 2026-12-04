# nx_profile.rb: written by mkxp-z NX when sdmc:/mkxp/options.ini has
# "frontend_profile = on". Times the game's per-frame Ruby methods (every
# method named update or refresh, every method of a few per-frame classes,
# and known costly helpers) as the game defines them, plus Bitmap creation,
# and every 200 frames logs the ones that took the most time per frame.
# "self" is a method's own time, without the profiled methods it calls (nor
# Graphics.update's frame wait); "incl" counts them, once even when the game
# stacks several aliases of the same method. Never raises into the game.
module NXProfile
  NAMES = %i[update refresh pbEventCommentInput pbGetTerrainTag position_shadow make_shadow
             pbUpdateSceneMap pbFrameUpdate pbBushDepthBitmap pbDayNightTint pbGetMetadata
             pbLoadMetadata getTone pbGetTimeNow load_bitmap fromCache pbScreenZoomX pbScreenZoomY
             pbScreenX pbScreenY pbScreenZ pbResolveBitmap pbGetTileBitmap]
  # Every method of these classes.
  CLASSES = %w[Sprite_Character ReflectedSprite AnimatedBitmap GifBitmap BitmapWrapper WeakRef
               WeakHashtable Game_Character Game_Event Spriteset_Map]
  REPORT_EVERY = 200
  @stats = Hash.new { |h, k| h[k] = [0, 0.0, 0.0] } # label => [calls, self s, incl s]
  @stack = [] # [label, start, time of profiled children]
  @busy = false
  @n = 0
  @frames = 0

  # The sandbox's monotonic clock is the engine's frame time (it moves once
  # per frame); the wall clock is the system's real time.
  def self.now
    Process.clock_gettime(Process::CLOCK_REALTIME)
  end

  def self.enter(label)
    @stack.push([label, now, 0.0])
  end

  def self.leave
    label, t0, child = @stack.pop
    return unless label
    t = now - t0
    parent = @stack.last
    parent[2] += t if parent
    s = @stats[label]
    s[0] += 1
    s[1] += t - child
    s[2] += t unless @stack.any? { |e| e[0] == label }
  end

  def self.log(s)
    $stdout.puts("[profile] #{s}")
    $stdout.flush
  rescue Exception
  end

  def self.frame
    @frames += 1
    return if @frames < REPORT_EVERY
    top = @stats.sort_by { |_, v| -v[1] }.first(22)
    lines = top.map { |k, v| format("%s self %.2f incl %.2f ms, %.1f calls", k, v[1] * 1000.0 / @frames, v[2] * 1000.0 / @frames, v[0].to_f / @frames) }
    log("per frame over #{@frames} frames: " + lines.join("; "))
    gc_report
    game_bench
    @stats.clear
    @frames = 0
  rescue Exception => e
    log("report failed: #{e.class}")
  end

  # Ruby's garbage collector over the last report: runs (minor/major) and
  # time per frame, and the live heap.
  @gc_last = nil
  @gc_majors = 0
  @major_by = Hash.new(0)

  # Each frame: why the full GCs (major_by) happened.
  def self.gc_frame
    m = GC.stat(:major_gc_count)
    if m != @gc_majors
      @major_by[GC.latest_gc_info(:major_by).inspect] += m - @gc_majors if @gc_majors > 0
      @gc_majors = m
    end
  end

  def self.gc_report
    st = GC.stat
    cur = [st[:count], st[:minor_gc_count], st[:major_gc_count], st[:time] || 0]
    if @gc_last
      d = cur.zip(@gc_last).map { |a, b| a - b }
      log(format("gc per frame: %.2f runs (%d minor, %d major in %d frames), %.2f ms; heap %d live slots, %d pages, %d MB malloc",
                 d[0].to_f / REPORT_EVERY, d[1], d[2], REPORT_EVERY, d[3].to_f / REPORT_EVERY,
                 st[:heap_live_slots], st[:heap_allocated_pages], (st[:malloc_increase_bytes] || 0) >> 20))
      log(format("gc full runs by cause: %s; old objects %d / limit %d, wb-unprotected %d / limit %d, oldmalloc %d / limit %d MB",
                 @major_by.map { |k, v| "#{k} #{v}" }.join(", "), st[:old_objects] || 0, st[:old_objects_limit] || 0,
                 st[:remembered_wb_unprotected_objects] || 0, st[:remembered_wb_unprotected_objects_limit] || 0,
                 (st[:oldmalloc_increase_bytes] || 0) >> 20, (st[:oldmalloc_increase_bytes_limit] || 0) >> 20))
      @major_by.clear
    end
    @gc_last = cur
  rescue Exception => e
    log("gc report failed: #{e.class}: #{e.message}")
  end

  # The game's own bush_depth, called 500 times with and without the GC.
  def self.game_bench
    pl = $game_player
    return unless pl && $game_map
    n = 500
    res = []
    [false, true].each do |off|
      GC.disable if off
      begin
        t0 = now
        i = 0
        while i < n
          pl.bush_depth
          i += 1
        end
        res << (now - t0) * 1e6 / n
      ensure
        GC.enable if off
      end
    end
    t0 = now
    GC.start(full_mark: false)
    minor = (now - t0) * 1e3
    t0 = now
    GC.start
    major = (now - t0) * 1e3
    log(format("game bench: $game_player.bush_depth %.1f us with GC, %.1f us without; one minor GC %.1f ms, one major GC %.1f ms",
               res[0], res[1], minor, major))
    parts_bench
  rescue Exception => e
    log("game bench failed: #{e.class}: #{e.message}")
  end

  # What bush_depth is made of, each part timed alone (GC off), and what the
  # profiler itself costs per wrapped call.
  def self.parts_bench
    pl = $game_player
    m = $game_map
    x = pl.x
    y = pl.y
    data = m.data
    tt = m.instance_variable_get(:@terrain_tags)
    # The last alias made is the outermost definition (Game_Player's).
    orig = pl.class.instance_methods.grep(/\Anx_profile_bush_depth_/).max_by { |s| s.to_s[/\d+\z/].to_i }
    parts = {
      "clock" => -> { now },
      "profiler enter+leave" => -> { enter("bench"); leave },
      "map.data" => -> { m.data },
      "data[x,y,0]" => -> { data[x, y, 0] },
      "terrain_tags[id]" => -> { tt[1] },
      "map.valid?" => -> { m.valid?(x, y) },
      "map.bush?" => -> { m.bush?(x, y) },
      "map.deepBush?" => -> { m.deepBush?(x, y) },
      "player.moving?" => -> { pl.moving? },
      "player.map" => -> { pl.map },
      "for i in [2,1,0]" => -> { for i in [2, 1, 0]; end },
    }
    parts["bush_depth unwrapped"] = -> { pl.send(orig) } if orig
    n = 300
    GC.disable
    res = parts.map do |k, f|
      t0 = now
      i = 0
      while i < n
        f.call
        i += 1
      end
      format("%s %.2f", k, (now - t0) * 1e6 / n)
    end
    GC.enable
    log("parts bench, us per call (GC off): " + res.join(", "))
    @stats.delete("bench")
  rescue Exception => e
    GC.enable
    log("parts bench failed: #{e.class}: #{e.message}")
  rescue Exception => e
    log("game bench failed: #{e.class}: #{e.message}")
  end

  def self.added(mod, name)
    return if @busy || name.to_s.start_with?("nx_")
    return unless NAMES.include?(name) || (mod.is_a?(Class) && CLASSES.include?(mod.name))
    return if name == :initialize && mod.name == "WeakRef"
    @busy = true
    begin
      @n += 1
      orig = :"nx_profile_#{name}_#{@n}"
      label = "#{mod.is_a?(Class) || mod.is_a?(Module) ? (mod.name || '?') : '?'}##{name}"
      was_private = mod.private_method_defined?(name)
      mod.send(:alias_method, orig, name)
      mod.send(:define_method, name) do |*a, &b|
        NXProfile.enter(label)
        begin
          send(orig, *a, &b)
        ensure
          NXProfile.leave
        end
      end
      mod.send(:ruby2_keywords, name) rescue nil
      mod.send(:private, name) if was_private
    rescue Exception => e
      log("#{mod}##{name} not profiled: #{e.class}")
    ensure
      @busy = false
    end
  end
end

class Module
  alias_method :nx_profile_method_added, :method_added
  private :nx_profile_method_added
  def method_added(name)
    nx_profile_method_added(name)
    NXProfile.added(self, name)
  end
  private :method_added
end

# Engine side: Bitmap creation, and the frame count from Graphics.update
# (defined before the game's scripts, so wrapped here directly).
class Bitmap
  alias_method :nx_profile_initialize, :initialize
  def initialize(*a)
    NXProfile.enter(a[0].is_a?(String) ? "Bitmap.new(file)" : "Bitmap.new(size)")
    begin
      nx_profile_initialize(*a)
    ensure
      NXProfile.leave
    end
  end
end

# Microbenchmark, once at the first frame: what a plain Ruby call and an
# engine call (from the Ruby sandbox into the C++ engine) cost, in us.
module NXProfile
  class Bench
    def m(a) a end
  end

  def self.bench
    n = 20000
    t = Table.new(10, 10, 3)
    o = Bench.new
    r = Rect.new(0, 0, 1, 1)
    tests = {
      "loop" => -> { i = 0; while i < n; i += 1; end },
      "ruby call" => -> { i = 0; while i < n; o.m(i); i += 1; end },
      "array[]" => -> { a = [1, 2, 3]; i = 0; while i < n; a[1]; i += 1; end },
      "Table#xsize" => -> { i = 0; while i < n; t.xsize; i += 1; end },
      "Table#[x,y,z]" => -> { i = 0; while i < n; t[1, 2, 0]; i += 1; end },
      "Rect#x" => -> { i = 0; while i < n; r.x; i += 1; end },
      "Rect#x=" => -> { i = 0; while i < n; r.x = i; i += 1; end },
    }
    res = tests.map do |k, f|
      t0 = now
      f.call
      format("%s %.2f", k, (now - t0) * 1e6 / n)
    end
    log("bench, us per iteration: " + res.join(", "))
  rescue Exception => e
    log("bench failed: #{e.class}: #{e.message}")
  end
end

module Graphics
  class << self
    alias_method :nx_profile_update, :update
    def update(*a)
      unless $nx_profile_benched
        $nx_profile_benched = true
        NXProfile.bench
      end
      NXProfile.gc_frame
      NXProfile.frame
      NXProfile.enter("Graphics.update")
      begin
        nx_profile_update(*a)
      ensure
        NXProfile.leave
      end
    end
  end
end

NXProfile.log("on")
