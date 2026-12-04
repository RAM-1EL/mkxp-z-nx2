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
    @stats.clear
    @frames = 0
  rescue Exception => e
    log("report failed: #{e.class}")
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

module Graphics
  class << self
    alias_method :nx_profile_update, :update
    def update(*a)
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
