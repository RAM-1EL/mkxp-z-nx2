# nx_profile.rb: written by mkxp-z NX when sdmc:/mkxp/options.ini has
# "frontend_profile = on". Times the game's per-frame Ruby methods (every
# method named update or refresh, and a few known costly helpers) as the game
# defines them, plus Bitmap creation, and every 200 frames logs the ones that
# took the most time per frame. Times are inclusive (a method's time counts
# the methods it calls). Never raises into the game.
module NXProfile
  NAMES = %i[update refresh pbEventCommentInput pbGetTerrainTag position_shadow make_shadow
             pbUpdateSceneMap pbFrameUpdate pbBushDepthBitmap]
  REPORT_EVERY = 200
  @stats = Hash.new { |h, k| h[k] = [0, 0.0] } # label => [calls, seconds]
  @busy = false
  @n = 0
  @frames = 0

  # The sandbox's monotonic clock is the engine's frame time (it moves once
  # per frame); the wall clock is the system's real time.
  def self.now
    Process.clock_gettime(Process::CLOCK_REALTIME)
  end

  def self.add(label, t)
    s = @stats[label]
    s[0] += 1
    s[1] += t
  end

  def self.log(s)
    $stdout.puts("[profile] #{s}")
    $stdout.flush
  rescue Exception
  end

  def self.frame
    @frames += 1
    return if @frames < REPORT_EVERY
    top = @stats.sort_by { |_, v| -v[1] }.first(18)
    lines = top.map { |k, v| format("%s %.2f ms, %.1f calls", k, v[1] * 1000.0 / @frames, v[0].to_f / @frames) }
    log("per frame over #{@frames} frames: " + lines.join("; "))
    @stats.clear
    @frames = 0
  rescue Exception => e
    log("report failed: #{e.class}")
  end

  def self.added(mod, name)
    return if @busy || !NAMES.include?(name)
    @busy = true
    begin
      @n += 1
      orig = :"nx_profile_#{name}_#{@n}"
      label = "#{mod.is_a?(Class) || mod.is_a?(Module) ? (mod.name || '?') : '?'}##{name}"
      was_private = mod.private_method_defined?(name)
      mod.send(:alias_method, orig, name)
      mod.send(:define_method, name) do |*a, &b|
        t0 = NXProfile.now
        begin
          send(orig, *a, &b)
        ensure
          NXProfile.add(label, NXProfile.now - t0)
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
    t0 = NXProfile.now
    begin
      nx_profile_initialize(*a)
    ensure
      NXProfile.add(a[0].is_a?(String) ? "Bitmap.new(file)" : "Bitmap.new(size)", NXProfile.now - t0)
    end
  end
end

module Graphics
  class << self
    alias_method :nx_profile_update, :update
    def update(*a)
      NXProfile.frame
      nx_profile_update(*a)
    end
  end
end

NXProfile.log("on")
