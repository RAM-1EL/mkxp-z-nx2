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

NXCompat.log("loaded")
