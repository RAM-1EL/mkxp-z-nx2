# nx_trace.rb: written by mkxp-z NX when sdmc:/mkxp/options.ini has
# "frontend_trace = on". Logs what the game does to sdmc:/mkxp/mkxp.log, to
# find where a crash happens. Never raises into the game.
module NXTrace
  # Games may redefine Kernel#caller (Xenoverse does): keep the original.
  CALLER = ::Kernel.instance_method(:caller)

  def self.where(obj)
    CALLER.bind(obj).call(3, 3)
  rescue Exception
    []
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

class Bitmap
  alias_method :nx_trace_initialize, :initialize
  def initialize(*a)
    NXTrace.log("Bitmap.new(#{NXTrace.args(a)})")
    nx_trace_initialize(*a)
  end
end

NXTrace.wrap(Graphics, %i[transition freeze snap_to_bitmap resize_screen fadeout fadein frame_rate=], "Graphics")
NXTrace.wrap(Audio, %i[bgm_play bgs_play me_play se_play bgm_stop me_stop], "Audio")

module Graphics
  class << self
    alias_method :nx_trace_update, :update
    def update(*a)
      @nx_trace_n = (@nx_trace_n || 0) + 1
      if @nx_trace_n % 20 == 0
        NXTrace.log("at " + NXTrace.where(self).join(" < ")[0, 300])
      end
      nx_trace_update(*a)
    end
  end
end

NXTrace.log("trace on")
