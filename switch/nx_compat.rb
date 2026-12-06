# nx_compat.rb: written by mkxp-z NX as a preload script (frontend_compat =
# on, the default). Fixes for games written for Ruby 1.8 (RPG Maker XP) that
# run on mkxp-z's Ruby 3. Each fix applies when the game defines the method
# it fixes, and only changes what Ruby 1.8 did differently.
module NXCompat
  @busy = false

  # Old Pokémon Essentials (v15-v17) read its binary data (dexdata.dat,
  # moves.dat...) through StringInput#getc, which returns @string[@pos]. In
  # Ruby 1.8 that is the byte as an Integer, in Ruby 3 a one-character String,
  # and fgetb/fgetw then fail ("comparison of String with 6 failed" when a
  # Pokémon is made). Bytes come back as Integers again.
  @n = 0

  def self.log(s)
    $stdout.puts("[compat] #{s}")
    $stdout.flush
  rescue Exception
  end

  def self.fix_getc(mod)
    @n += 1
    orig = :"nx_compat_getc_#{@n}"
    mod.send(:alias_method, orig, :getc)
    mod.send(:define_method, :getc) do |*a|
      c = send(orig, *a)
      c.is_a?(String) && !c.empty? ? c.unpack1("C") : c
    end
  end

  # Games for Ruby 1.8 add `alias getbyte []`, `alias setbyte []=` and
  # `alias bytesize size` to String (Xenoverse does, three times), as 1.8 had
  # no getbyte and its String#[] returned a byte. In Ruby 3, [] returns a
  # String and size counts characters: the real methods, which do what the
  # game meant, are put back.
  STRING_METHODS = %i[getbyte setbyte bytesize].to_h { |m| [m, String.instance_method(m)] }

  def self.fix_string(mod, name)
    mod.send(:define_method, name, STRING_METHODS[name])
  end

  FIXES = {
    ["StringInput", :getc] => method(:fix_getc),
    ["String", :getbyte] => ->(mod) { fix_string(mod, :getbyte) },
    ["String", :setbyte] => ->(mod) { fix_string(mod, :setbyte) },
    ["String", :bytesize] => ->(mod) { fix_string(mod, :bytesize) },
  }

  def self.added(mod, name)
    return if @busy || !mod.is_a?(Class)
    fix = FIXES[[mod.name, name]]
    return unless fix
    @busy = true
    begin
      fix.call(mod)
      log("fixed #{mod.name}##{name}")
    rescue Exception => e
      log("#{mod.name}##{name} not fixed: #{e.class}: #{e.message}")
    ensure
      @busy = false
    end
  end
end

class Module
  alias_method :nx_compat_method_added, :method_added
  private :nx_compat_method_added
  def method_added(name)
    nx_compat_method_added(name)
    NXCompat.added(self, name)
  end
  private :method_added
end

# Games written for RPG Maker XP that run at 512x384 (old Essentials, e.g.
# Xenoverse) redefine Graphics.width/height in Ruby to answer 512x384, and
# change the real resolution only from a function a later script replaces
# with a stub, so mkxp-z stayed at XP's 640x480: the game drew in its
# top-left corner, shown at 0.8x. Here, when the game's Graphics.width and
# height differ from the real ones, the real resolution follows them.
module NXScreen
  REAL_W = Graphics.method(:width)
  REAL_H = Graphics.method(:height)
  RESIZE = Graphics.method(:resize_screen) rescue nil

  def self.check
    return unless RESIZE
    w = Graphics.width
    h = Graphics.height
    return unless w.is_a?(Integer) && h.is_a?(Integer) && w >= 160 && h >= 120 && w <= 4096 && h <= 4096
    rw = REAL_W.call
    rh = REAL_H.call
    return if w == rw && h == rh
    NXCompat.log("screen #{rw}x#{rh} -> #{w}x#{h} (the game's Graphics.width/height)")
    RESIZE.call(w, h)
  rescue Exception => e
    NXCompat.log("screen check failed: #{e.class}: #{e.message}")
  end
end

# Constant redefinition warnings: Essentials games redefine thousands of
# constants (PBMoves, PBItems... at each load, and every script again after
# an F12 reset). Each warning was one write to the SD card: ~5,500 lines and
# a long black screen after F12. They are counted, not written.
module NXQuiet
  @dropped = 0
  class << self
    attr_accessor :dropped
  end
end

module Warning
  def self.warn(msg, *args, **kw)
    if msg.include?("already initialized constant") || msg.include?("previous definition of")
      NXQuiet.dropped += 1
      return nil
    end
    super
  end
end

class << Graphics
  alias_method :nx_screen_update, :update
  def update(*args)
    NXScreen.check
    if NXQuiet.dropped != @nx_quiet_logged
      @nx_quiet_logged = NXQuiet.dropped
      NXCompat.log("#{@nx_quiet_logged} constant redefinition warnings hidden so far")
    end
    nx_screen_update(*args)
  end
end

NXCompat.log("loaded")
