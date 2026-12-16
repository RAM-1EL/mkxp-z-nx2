# nx_compat.rb: preload script of mkxp-z NX2 (always run) and of the libretro
# build (frontend_compat = on, the default). Fixes for games written for Ruby
# 1.8 (RPG Maker XP) or for Windows that run on mkxp-z's Ruby 3 on the
# Switch. Each fix applies when the game needs it, and only changes what
# differs from Windows.
module NXCompat
  @busy = false

  # Games made for Ruby 3 (Essentials v19 and later, on mkxp-z) expect Ruby 3
  # behaviour: the Ruby 1.8 fixes below leave them alone.
  def self.ruby3_game?
    defined?(::Essentials::VERSION) ? true : false
  end

  # Text placed as on RPG Maker for Windows (font.cpp: usWin metrics)
  # rather than as on mkxp-z (hhea): games not made for mkxp-z, i.e. neither
  # Essentials v19+ nor shipping an mkxp.json. Asked once by the engine, at
  # the first font it opens.
  def self.windows_text_layout?
    return false if ruby3_game?
    json = (File.exist?("mkxp.json") rescue false)
    log("text layout: #{json ? "mkxp-z (mkxp.json)" : "Windows (game made for RGSS)"}")
    !json
  end

  # 1 (XP), 2 (VX), 3 (VX Ace)
  def self.rgss
    @rgss ||= defined?(::NX2) && ::NX2.respond_to?(:rgss_version) ? ::NX2.rgss_version : (defined?(::RGSS_VERSION) ? 3 : 1)
  end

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
      c.is_a?(String) && !c.empty? && !NXCompat.ruby3_game? ? c.unpack1("C") : c
    end
  end

  # Pokemon Uranium's StringInput (data in memory read as a file) inherits
  # from IO without being an open file. Ruby 3's Marshal.load reads an IO
  # through getbyte, which IO answers with "uninitialized stream": its
  # translations, among others, failed to load. getbyte reads from the
  # string, through the game's own read.
  # Ruby 3's Marshal.load reads a port with getbyte and read (Ruby 1.8:
  # getc): Essentials v18's StringInput, not an IO, had no getbyte, so
  # Marshal.load refused it ("instance of IO needed") and Project Revival
  # ran without Data/messages.dat (Pokemon, move and map names...).
  def self.fix_string_input(mod)
    if mod <= ::IO
      return unless mod.instance_method(:getbyte).owner == ::IO
    elsif mod.method_defined?(:getbyte)
      return
    end
    mod.send(:define_method, :getbyte) do
      c = read(1)
      c.nil? || c.empty? ? nil : c.getbyte(0)
    end
  end

  # Pokemon Essentials' script switches ("s:onEvent?", "s:tsOff?(\"A\")",
  # "s:Time.now.hour<6||..." in the switch names): Game_Event#switchIsOn?
  # compiled them with eval at every event refresh. In Pokemon Uranium's
  # Moki Town, ~90 evals a second took the frame rate from 60 to ~35 (the
  # game's logic went from 5 to 19 ms a frame). Each one is compiled once,
  # inside the class (constants as before), and run on the event.
  SCRIPT_SWITCHES = {}

  # Switch names: $data_system in standard Essentials, $cache.RXsystem in
  # Pokemon Reborn (which never sets $data_system).
  def self.switch_name(id)
    sys = $data_system
    sys = ($cache.RXsystem rescue nil) if sys.nil? && defined?($cache) && $cache
    (sys.switches[id] rescue nil)
  end

  def self.fix_script_switches(mod)
    @n += 1
    orig = :"nx_compat_switchIsOn_#{@n}"
    mod.send(:alias_method, orig, :switchIsOn?)
    mod.send(:define_method, :switchIsOn?) do |id|
      name = NXCompat.switch_name(id)
      return send(orig, id) unless name.is_a?(String) && name.start_with?("s:")
      code = name[2..]
      fn = SCRIPT_SWITCHES[[mod, code]] ||= mod.class_eval("lambda { #{code}\n}", "(switch #{id})")
      instance_exec(&fn)
    end
  end

  # MGC's H-Mode7 (maps tagged [HM7] drawn in perspective) needs a native
  # library the Switch doesn't have. Pokemon Insurgence 2.0.3 asks it
  # (HM7.available?) and raised HM7::Error on its first [HM7] map, which
  # every new game passes through (the Soar map over Torren). Without the
  # library, such maps stay ordinary flat maps: Game_System#hm7 is kept
  # false, as on a map without the tag.
  def self.fix_hm7(mod)
    @n += 1
    orig = :"nx_compat_hm7_set_#{@n}"
    mod.send(:alias_method, orig, :hm7=)
    mod.send(:define_method, :hm7=) do |v|
      if v && defined?(::HM7) && ::HM7.respond_to?(:available?) && !(::HM7.available? rescue false)
        NXCompat.log("H-Mode7 map shown flat (no native H-Mode7 library)") unless NXCompat.instance_variable_get(:@hm7_logged)
        NXCompat.instance_variable_set(:@hm7_logged, true)
        v = false
      end
      send(orig, v)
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
    ["StringInput", :read] => ->(mod) { fix_string_input(mod) },
    ["Game_Event", :switchIsOn?] => ->(mod) { fix_script_switches(mod) },
    ["Game_CommonEvent", :switchIsOn?] => ->(mod) { fix_script_switches(mod) },
    ["Game_System", :hm7=] => ->(mod) { fix_hm7(mod) },
    ["Window_TextEntry_Keyboard", :update] => ->(mod) { fix_text_entry(mod) },
    ["Object", :map_alt_sprite_letters_for_pokemon] => ->(mod) { fix_alt_sprites(mod) },
    ["Object", :update_passable_tiles] => ->(mod) { fix_passable_tiles(mod) },
    ["Object", :get_raw_keystates] => ->(mod) { fix_raw_keystates(mod) },
    ["Object", :pbValidateVersion] => ->(mod) { fix_old_poke_updater(mod) },
    ["Object", :openUrlInBrowser] => ->(mod) { fix_open_url(mod) },
    ["Interpreter", :execute_script] => ->(mod) { fix_link_then_quit(mod) },
    ["Object", :common_keystate] => ->(mod) { fix_mouse_keystate(mod) },
    ["Bitmap", :export_png] => ->(mod) { fix_bitmap_export(mod) },
    ["Bitmap", :getData] => ->(mod) { fix_rgss_pixels(mod) },
    ["Bitmap", :saveToPng] => ->(mod) { fix_rgss_pixels(mod) },
    ["Array", :first] => ->(mod) { fix_array_ends(mod, :first) },
    ["Array", :last] => ->(mod) { fix_array_ends(mod, :last) },
    ["String", :getbyte] => ->(mod) { fix_string(mod, :getbyte) },
    ["String", :setbyte] => ->(mod) { fix_string(mod, :setbyte) },
    ["String", :bytesize] => ->(mod) { fix_string(mod, :bytesize) },
  }

  # Essentials' keyboard text field (names, etc.) starts with the current
  # text ("Red"): the Switch keyboard opens with it, and its result replaces
  # the field instead of being appended to it ("RedL").
  module KbdEntry
    def initialize(*a, &b)
      super
      NX2.kbd_initial(text.to_s) rescue nil
    end

    def text=(v)
      super
      NX2.kbd_initial(text.to_s) rescue nil
    end

    def update
      self.text = "" if (NX2.kbd_take_reset rescue false)
      super
      nx_win32_keyboard if active
    end

    def dispose
      SET_TEXT_INPUT.call(false) if @nx_drive
      super
    end

    SET_TEXT_INPUT = ::Input.method(:text_input=)
    TEXT_INPUT = ::Input.method(:text_input)
    GETS = ::Input.method(:gets)

    # Essentials up to v18 types from the Windows keyboard (ToUnicode) and
    # never asks for text input: the Switch keyboard never opened (Project
    # Revival's name). The field opens it itself, then types its text in;
    # mkxp-z then presses Enter (Escape when cancelled), as for v19+.
    def nx_win32_keyboard
      if @nx_drive.nil?
        @nx_drive = !(TEXT_INPUT.call rescue true)
        NXCompat.log("text entry: Switch keyboard opened for the game") if @nx_drive
      end
      return unless @nx_drive
      SET_TEXT_INPUT.call(true)
      reset = (NX2.kbd_take_reset rescue false)
      loop do
        c = GETS.call
        break if c.nil? || c.empty?
        if reset
          self.text = ""
          reset = false
        end
        insert(c)
      end
      self.text = "" if reset
    end
  end

  def self.fix_text_entry(mod)
    return unless defined?(::NX2) && ::NX2.respond_to?(:kbd_take_reset)
    mod.send(:prepend, KbdEntry) unless mod.ancestors.include?(KbdEntry)
  end

  # Infinite Fusion reads its 6.6 MB sprite credits CSV (250,000 lines)
  # again on every call of map_alt_sprite_letters_for_pokemon, ~1 s on the
  # Switch at each map change. Same answers from a search of the file kept
  # in memory (~4 ms on a PC).
  module AltSprites
    @data = nil
    @stamp = nil

    # The whole file in memory (6.6 MB), read again if its size or date
    # changes. Parsing it into an index cost ~1 s on a PC, ~10 s here.
    def self.data(path)
      stamp = [File.size(path), File.mtime(path)]
      return @data if !@data.nil? && stamp == @stamp
      @stamp = stamp
      @data = File.binread(path)
      # A line starting with whitespace (the game strips it) would be
      # missed: then the game's method answers.
      @data = false if @data.match?(/^[ \t\v\f\r]/n)
      @data
    end

    # nil: let the game's method answer (names ending in a letter or empty).
    # Only the lines starting with the name, then letters, then a comma or
    # the line end are looked at, with the game's own parsing.
    def self.lookup(name)
      return nil unless name.is_a?(String) && name =~ /[^a-zA-Z]\z/
      path = ::Settings::CREDITS_FILE_PATH
      return nil unless (d = data(path))
      re = /^#{Regexp.escape(name.b)}[a-zA-Z]*(?:,|\s*$)[^\n]*/n
      ret = {}
      d.scan(re) do |line|
        row = line.force_encoding(Encoding::UTF_8).strip.split(",")
        sprite_name = row[0]
        next unless sprite_name&.start_with?(name)
        suffix = sprite_name[name.length..-1] || ""
        if suffix.empty?
          ret[""] = row[2]
          next
        end
        next unless suffix.match?(/\A[a-zA-Z]+\z/)
        ret[suffix] = row[2]
      end
      ret
    end
  end

  # No check against the game's method at run time (it cost ~1 s at the
  # first call): host-tested on the user's file, same answers for every name.
  def self.fix_alt_sprites(mod)
    return unless defined?(::Settings::CREDITS_FILE_PATH)
    orig = mod.instance_method(:map_alt_sprite_letters_for_pokemon)
    mod.send(:define_method, :map_alt_sprite_letters_for_pokemon) do |name|
      fast = (AltSprites.lookup(name) rescue nil)
      fast || orig.bind(self).call(name)
    end
    mod.send(:private, :map_alt_sprite_letters_for_pokemon)
  end

  # Pokemon Reborn's pathfinding (VASP) rebuilds its list of blocked tiles
  # on every map change, before the change, so on the map being left: each
  # tile is tested with passable?, which walks every event of the map
  # (Reborn City: 68x76 tiles x 179 events, ~925,000 checks per transfer).
  # The list is only read by calc_path, which rebuilds it first: the call
  # from the map-change handler (a block) is skipped.
  def self.fix_passable_tiles(mod)
    orig = mod.instance_method(:update_passable_tiles)
    mod.send(:define_method, :update_passable_tiles) do |*a|
      loc = caller_locations(1, 1)&.first
      next nil if loc && loc.label.to_s.start_with?("block")
      orig.bind(self).call(*a)
    end
    mod.send(:private, :update_passable_tiles)
  end

  # Essentials v18 redefines Array#first and #last without their count
  # argument (self[0], self[-1]): first(n) raised ArgumentError everywhere,
  # in Ruby's own library and here (Project Revival: the profile report).
  # The game's version answers without an argument, Ruby's with one.
  ARRAY_ENDS = { first: ::Array.instance_method(:first), last: ::Array.instance_method(:last) }

  def self.fix_array_ends(mod, name)
    game = mod.instance_method(name)
    return if game.arity != 0
    ruby = ARRAY_ENDS[name]
    mod.send(:define_method, name) do |*a|
      a.empty? ? game.bind_call(self) : ruby.bind_call(self, *a)
    end
  end

  # win32_wrap.rb answers GetAsyncKeyState / GetKeyState from the keyboard
  # alone: the Switch buttons are added here (NXPadKeys).
  def self.fix_raw_keystates(mod)
    orig = mod.instance_method(:get_raw_keystates)
    mod.send(:define_method, :get_raw_keystates) do |*a|
      NXPadKeys.merge(orig.bind(self).call(*a))
    end
    mod.send(:private, :get_raw_keystates)
  end

  # win32_wrap.rb answers GetAsyncKeyState(VK_LBUTTON/RBUTTON/MBUTTON) with
  # Input.press?(Input::MOUSELEFT...): a game whose own Input.press? reads
  # GetAsyncKeyState (Pokemon Empyrean's PSystem_Controls) went round in
  # circles and stopped on its half-updated key table ("undefined method `>'
  # for nil"). Mouse buttons are read from mkxp-z's own Input, kept here
  # before the game's scripts replace it.
  NATIVE_INPUT_PRESS = (::Input.method(:press?) rescue nil)
  MOUSE_VKEYS = { 1 => :MOUSELEFT, 2 => :MOUSERIGHT, 4 => :MOUSEMIDDLE }
    .to_h { |vk, n| [vk, (::Input.const_get(n) rescue nil)] }

  def self.fix_mouse_keystate(mod)
    orig = mod.instance_method(:common_keystate)
    mod.send(:define_method, :common_keystate) do |vkey, *a|
      if MOUSE_VKEYS.key?(vkey)
        c = MOUSE_VKEYS[vkey]
        next (c && NATIVE_INPUT_PRESS && NATIVE_INPUT_PRESS.call(c)) ? 1 : 0
      end
      orig.bind(self).call(vkey, *a)
    end
    mod.send(:private, :common_keystate)
  end

  # Zeus81's Bitmap Export (Pokemon Empyrean's player sprite, built from
  # clothing layers and saved to Graphics/Characters) reads the pixels from
  # RPG Maker's own memory through RtlMoveMemory: here it read zeros and wrote
  # fully transparent PNGs, an invisible player. Its methods are rewritten on
  # Bitmap#raw_data (RGBA, top row first); get_data / set_data keep the
  # Windows layout the script uses (BGRA, bottom row first), so bitmaps it
  # marshals stay readable both ways.
  def self.bgra_flip(data, w, h)
    rows = data.unpack("a#{w * 4}" * h).reverse.join
    rows.unpack("V*").map { |v| (v & 0xff00ff00) | ((v & 0xff) << 16) | ((v >> 16) & 0xff) }.pack("V*")
  end

  # PNG from Bitmap#raw_data, written through Ruby's File (so the save
  # folder redirection applies, unlike Bitmap#to_file in C).
  def self.write_png(bmp, filename)
    raw = bmp.raw_data
    w4 = bmp.width * 4
    z = Zlib::Deflate.new(9)
    bmp.height.times { |y| z << "\0" << raw.byteslice(y * w4, w4) }
    idat = z.finish
    z.close
    chunk = ->(f, t, d) { f.write([d.bytesize].pack("N"), t, d, [Zlib.crc32(t + d)].pack("N")) }
    File.open(filename, "wb") do |f|
      f.write("\x89PNG\r\n\x1a\n".b)
      chunk.(f, "IHDR", [bmp.width, bmp.height, 8, 6, 0, 0, 0].pack("N2C5"))
      chunk.(f, "IDAT", idat)
      chunk.(f, "IEND", "")
    end
  end

  # Essentials v16-v18 Sprite_Resizer: Bitmap#getData / #setData copy the
  # pixels out of RPG Maker's memory (RtlMoveMemory on #address), and the
  # callers index the String Ruby 1.8 style, data[i] an Integer byte. Here the
  # copy read nothing and Ruby 3 gives a one-letter String: Sage's battle
  # transition (BitmapTransition) crashed on "undefined method `/' for String".
  # Rewritten on Bitmap#raw_data in a String whose [] / []= take bytes. Layout
  # RGBA, top row first instead of BGRA bottom-up: no caller depends on it
  # (the transition compares two bitmaps alike, asOpaque writes byte 3 =
  # alpha in both), and saveToPng goes through write_png.
  def self.fix_rgss_pixels(mod)
    mod.send(:define_method, :getData) { NXByteString.new(raw_data) }
    mod.send(:define_method, :setData) do |data|
      data = data.pack("C*") if data.is_a?(Array)
      self.raw_data = data
    end
    mod.send(:define_method, :saveToPng) { |filename| NXCompat.write_png(self, filename) }
  end

  def self.fix_bitmap_export(mod)
    mod.send(:define_method, :last_row_address) { 0 }
    mod.send(:define_method, :get_data) do
      NXCompat.bgra_flip(raw_data, width, height)
    end
    mod.send(:define_method, :set_data) do |data|
      self.raw_data = NXCompat.bgra_flip(data, width, height)
    end
    mod.send(:define_method, :_dump) do |_level = -1|
      Marshal.dump([width, height, Zlib::Deflate.deflate(get_data, 9)])
    end
    mod.define_singleton_method(:_load) do |dump|
      w, h, data = *Marshal.load(dump)
      b = new(w, h)
      b.set_data(Zlib::Inflate.inflate(data))
      b
    end
    mod.send(:define_method, :export_png) do |filename, &on_finish|
      NXCompat.write_png(self, filename)
      on_finish.call if on_finish
    end
    mod.send(:define_method, :export_bmp) do |filename|
      data = get_data
      File.open(filename, "wb") do |f|
        f.write(["BM", data.bytesize + 54, 0, 54, 40, width, height, 1, 32, 0, data.bytesize, 0, 0, 0, 0].pack("a2L6S2L6"))
        f.write(data)
      end
    end
  end

  # Graphics.delta (time since the last frame) was in microseconds up to
  # mkxp-z 2.3, in seconds since 2.4 (this build). Essentials v20.x, made for
  # 2.3, defines Graphics.delta_s as delta / 1_000_000: a million times too
  # small here, so every timed loop (battle intro flashes, weather, play
  # time...) never ended (Radiant Topaz: battle music over the overworld,
  # the intro's 0.4 s flash waiting forever). delta_s means seconds: it
  # returns Graphics.delta as it is.
  #
  # The same games wait 0.5 s after an error message with System.delta, also
  # in microseconds then: `until (System.delta - t) >= 500000` lasted 5.8
  # days here, a freeze after any error the game survives (Infinite Fusion,
  # Tectonic, Radiant Topaz). For them System.delta is in microseconds again;
  # System.uptime (new in 2.4) stays in seconds.
  def self.fix_delta_s(mod)
    real = ::Graphics.delta.to_f
    micro = real > 0 && mod.delta_s.to_f < real / 1000
    mod.define_singleton_method(:delta_s) { ::Graphics.delta.to_f }
    return unless micro && ::System.respond_to?(:delta)
    seconds = ::System.method(:delta)
    ::System.define_singleton_method(:delta) { (seconds.call * 1_000_000).to_i }
    log("System.delta in microseconds (game made for mkxp-z 2.3 or older)")
  end

  # Pokemon Reborn writes its battle log (AI scoring, ~20 lines per enemy
  # move choice) with one File.open per line, after File.exist? checks on
  # the folder and file: ~7 ms each on the SD card, a 0.3 s stall per turn.
  # Lines are kept in memory and appended at most once a second (and at
  # exit) by NXDebugLog; same file, same content.
  # Only Reborn's shape (one argument, a log file opened per line) is
  # replaced: Pokemon Rejuvenation's PBDebug.log takes a debugonly: keyword
  # and writes to a file kept open for the battle (already fast).
  def self.fix_debug_log(mod, name)
    params = mod.method(name).parameters
    raise "not the one-line-per-open shape (#{params.inspect})" unless params.size == 1 && params[0][0] == :req
    raise "keeps its log file open (@@logfile)" if mod.class_variable_defined?(:@@logfile)
    mod.define_singleton_method(name) do |msg|
      next unless $INTERNAL
      file = (mod.class_variable_get(:@@filename) rescue "")
      next if file.nil? || file == ""
      NXDebugLog.add(file, mod.class_variable_get(:@@foldername), "#{msg}\r\n")
    end
  end

  # Singleton methods: Encryption.xor (Infinite Fusion) decrypts its data
  # files byte by byte in Ruby (~2 s at startup); NX2.xor does it in C. The
  # result is compared with the game's method on a sample first.
  SFIXES = {
    ["Encryption", :xor] => ->(mod) { fix_xor(mod) },
    ["MapFactoryHelper", :getMapDims] => ->(mod) { fix_map_dims(mod) },
    ["Updater", :shouldUseBuiltInUpdater?] => ->(mod) { fix_updater(mod) },
    ["PokeUpdater", :validate_version] => ->(mod) { fix_poke_updater(mod) },
    ["FontInstaller", :install] => ->(mod) { fix_font_installer(mod) },
    ["Graphics", :delta_s] => ->(mod) { fix_delta_s(mod) },
    ["PBDebug", :log] => ->(mod) { fix_debug_log(mod, :log) },
    ["PBDebug", :dump] => ->(mod) { fix_debug_log(mod, :dump) },
    ["Graphics", :play_movie] => ->(mod) { fix_movie_player(mod) },
    ["Graphics", :snap_to_bitmap] => ->(mod) { fix_snap_to_bitmap(mod) },
  }

  # Old Essentials (XP, whose RGSS had no screenshot) define
  # Graphics.snap_to_bitmap themselves: a Windows capture through
  # rubyscreen.dll and a BMP in %TEMP%, or a stub answering nil. Here that is
  # always nil, and mkxp-z gives XP games the VX-era sprite effects
  # (wave_amp, radial_blur) these games test for before taking a screenshot:
  # Pokemon Zeta's battle intro picked such an effect one time in 15 and
  # crashed on nil.dispose. mkxp-z's own screenshot is put back.
  NATIVE_SNAP = (::Graphics.method(:snap_to_bitmap) rescue nil)

  def self.fix_snap_to_bitmap(mod)
    raise "VX Ace game: its own snap_to_bitmap is kept" unless rgss < 3
    raise "no native snap_to_bitmap" unless NATIVE_SNAP
    mod.define_singleton_method(:snap_to_bitmap) { |*_a| NATIVE_SNAP.call }
  end

  # Video players written for Windows (Zeus Video Player in Pokemon Empyrean:
  # Graphics.play_movie through MCI) wait in a GetMessage loop for a window
  # message that never comes here: the game froze at its first video. The
  # game's play_movie is replaced by mkxp-z's own player when the video
  # exists as Ogg Theora (.ogv) beside the original; otherwise the video is
  # skipped (logged). Only for players built on MCI (or RGSS1/2 games, whose
  # RPG Maker had no play_movie): a VX Ace game extending the real one keeps
  # it.
  NATIVE_PLAY_MOVIE = (::Graphics.method(:play_movie) rescue nil)

  def self.fix_movie_player(mod)
    return unless NATIVE_PLAY_MOVIE
    mci = mod.const_defined?(:MciSendString, false) || rgss < 3
    raise "not a Windows (MCI) video player" unless mci
    mod.define_singleton_method(:play_movie) do |filename, cancellable = true, *_rest|
      base = filename.to_s.tr("\\", "/").sub(/\.[^.\/]*\z/, "")
      ogv = %w[.ogv .ogg].map { |e| base + e }.find { |f| File.exist?(f) }
      if ogv
        NXCompat.log("movie #{filename}: played as #{ogv}")
        NATIVE_PLAY_MOVIE.call(ogv, 100, cancellable ? true : false)
      else
        NXCompat.log("movie #{filename}: Windows video player, skipped (no .ogv beside it)")
      end
      nil
    end
  end

  # Essentials' MapFactoryHelper.getMapDims loads a whole map file to learn
  # its width and height: the first map with connections loads every
  # connected map (Pokemon Uranium: 32 maps, 2.8 MB, a 320 ms freeze on
  # entering Moki Town). Both values are read from the file's bytes instead:
  # the map's @width/@height and its tile Table's header must agree, or the
  # game's method answers.
  LOAD_DATA = (::Kernel.instance_method(:load_data) rescue nil)
  MAP_DIMS = {}

  def self.marshal_int(s, i)
    c = s.getbyte(i)
    return nil unless c
    c -= 256 if c > 127
    return [0, i + 1] if c == 0
    return [c - 5, i + 1] if c > 4 && c < 128
    return nil unless c.between?(1, 4)
    v = 0
    c.times { |k| v |= s.getbyte(i + 1 + k) << (8 * k) }
    [v, i + 1 + c]
  end

  def self.map_dims_from(raw)
    w = h = nil
    { "@width" => :w, "@height" => :h }.each do |name, key|
      j = raw.rindex([name.size + 5].pack("C") + name + "i")
      return nil unless j
      v, = marshal_int(raw, j + 1 + name.size + 1)
      key == :w ? (w = v) : (h = v)
    end
    t = raw.index("Table")
    return nil unless t && raw.index("Table", t + 1).nil?
    _len, k = marshal_int(raw, t + 5)
    return nil unless k
    _dim, xs, ys = raw.byteslice(k, 12).to_s.unpack("l<3")
    return nil unless w && h && w > 0 && h > 0 && xs == w && ys == h
    [w, h]
  end

  def self.fix_map_dims(mod)
    return unless LOAD_DATA
    orig = mod.method(:getMapDims)
    mod.define_singleton_method(:getMapDims) do |id|
      d = MAP_DIMS[id]
      d ||= begin
        raw = LOAD_DATA.bind_call(self, format("Data/Map%03d.rxdata", id), true)
        MAP_DIMS[id] = NXCompat.map_dims_from(raw) if raw.is_a?(String)
      rescue StandardError
        nil
      end
      d ? d.dup : orig.call(id)
    end
  end

  # Pokemon Reborn's built-in updater downloads patch.zip from its site and
  # extracts it over the game: the Windows release's patches, which must not
  # land on this build. Off, as on its dev version (no update check, no
  # "Update available" entry on the load screen).
  def self.fix_updater(mod)
    mod.define_singleton_method(:shouldUseBuiltInUpdater?) { false }
  end

  # "Pokemon Essentials Game Updater" plugin (Pokemon Anil, Fuso's Meteor,
  # Reforged Bronze): reads the latest version from a pastebin, then offers
  # the Windows download or runs the Windows updater (IO.popen, exit!). Every
  # check goes through validate_version: no check, nothing offered.
  def self.fix_poke_updater(mod)
    mod.define_singleton_method(:validate_version) { |*| nil }
  end

  # Essentials' FontInstaller (v16-v18 load screen) copies the game's fonts to
  # the Windows fonts folder: here "\\Windows\\Fonts\\", which fails, so each
  # start shows "fonts missing, copy them yourself" (Opalo, Sage, Bushido...).
  # mkxp-z already loads the fonts in the game's Fonts/ folder.
  def self.fix_font_installer(mod)
    mod.define_singleton_method(:install) { |*| NXCompat.log("FontInstaller.install skipped (Fonts/ loaded by mkxp-z)"); nil }
  end

  # The plugin's older form (Fuso's Meteor): global pbValidateVersion(url,
  # update, from_update_button), same check.
  def self.fix_old_poke_updater(mod)
    mod.send(:define_method, :pbValidateVersion) { |*| nil }
    mod.send(:private, :pbValidateVersion)
  end

  # Infinite Fusion's openUrlInBrowser: no browser here, the link is shown.
  def self.fix_open_url(mod)
    mod.send(:define_method, :openUrlInBrowser) do |url = ""|
      NXCompat.log("openUrlInBrowser(#{url.inspect}): no web browser, link shown")
      pbMessage("Web links can't be opened on the Switch. The link is:\n#{url}")
      nil
    end
    mod.send(:private, :openUrlInBrowser)
  end

  # Infinite Fusion's first question (where was the game downloaded from?):
  # "website" and "other" show a warning about fake sites, then an event
  # script opens the game's Discord in the browser and quits ($scene = nil).
  # Here that looked like a crash to the homebrew menu. The warning and the
  # link are kept, then the event ends as it does after the other answers,
  # and the game goes on (without that end, the warning loops forever).
  def self.link_then_quit?(script)
    script.is_a?(String) && script.match?(/^\s*\$scene\s*=\s*nil\s*$/) &&
      script.match?(/openUrlInBrowser|^\s*#\s*Quit game/i)
  end

  def self.fix_link_then_quit(mod)
    orig = mod.instance_method(:execute_script)
    mod.send(:define_method, :execute_script) do |script|
      next orig.bind_call(self, script) unless NXCompat.link_then_quit?(script)
      NXCompat.log("event script opens a link then quits the game: the game goes on")
      r = orig.bind_call(self, script.gsub(/^\s*\$scene\s*=\s*nil\s*$/, ""))
      command_end
      r
    end
  end

  def self.fix_xor(mod)
    return unless defined?(::NX2) && ::NX2.respond_to?(:xor) && mod.const_defined?(:ENCRYPTION_KEY)
    key = mod::ENCRYPTION_KEY
    return unless key.is_a?(Array) && !key.empty? && key.all? { |b| b.is_a?(Integer) && b.between?(0, 255) }
    kstr = key.pack("C*")
    orig = mod.method(:xor)
    sample = (0..255).to_a.pack("C*") * 3 + "Infinite Fusion \u00e9".b
    raise "result differs from the game's" unless orig.call(sample) == ::NX2.xor(sample, kstr)
    mod.define_singleton_method(:xor) { |data| ::NX2.xor(data, kstr) }
  end

  def self.sadded(mod, name)
    return if @busy
    fix = SFIXES[[(mod.name rescue nil), name]]
    return unless fix
    @busy = true
    begin
      fix.call(mod)
      log("fixed #{mod.name}.#{name}")
    rescue Exception => e
      log("#{mod.name}.#{name} not fixed: #{e.class}: #{e.message}")
    ensure
      @busy = false
    end
  end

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
class Module
  def singleton_method_added(name)
    super
    NXCompat.sadded(self, name)
  end
  private :singleton_method_added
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
    return unless RESIZE && NXCompat.rgss == 1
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

# Freezes without the trace: the first frame and every gap of 200 ms or
# more between two frames, in seconds of the same clock as the "[nx]" lines
# of mkxp-err.log (t=...). One clock read per frame.
module NXFreeze
  @last = nil
  @n = 0
  def self.now
    Process.clock_gettime(Process::CLOCK_MONOTONIC)
  rescue Exception
    nil
  end
  NXCompat.log(format("scripts start at t=%.3f", now || 0))

  def self.frame
    t = now
    return unless t
    if @last.nil?
      NXCompat.log(format("first frame at t=%.3f", t))
    elsif t - @last >= 0.2 && @n < 300
      @n += 1
      # The game's own position: the first frames outside the preloads.
      bt = (::Thread.current.backtrace || []).reject { |l| l.include?("/system/nx2/") || l.include?("win32_wrap") }
      NXCompat.log(format("freeze %d ms before t=%.3f (frame %d) at %s", ((t - @last) * 1000).round, t,
                          (Graphics.frame_count rescue -1), bt[0, 3].join(" < ")[0, 300]))
    end
    @last = t
    speed(t)
  rescue Exception
  end

  # Fast forward (Infinite Fusion's "Spped Up.rb" and the like) runs the
  # game's logic several times per drawn frame: Input.update counts logic
  # frames, this method drawn ones. Logged every 2 s while logic runs at
  # least 1.3x faster than drawing, with the time spent drawing (inside
  # Graphics.update, wait for the next frame included) against the rest.
  @logic = 0
  @drawn = 0
  @draw_s = 0.0
  @win = nil
  @nspeed = 0
  def self.logic_tick
    @logic += 1
  end

  def self.draw_time(s)
    @draw_s += s
  end

  def self.speed(t)
    @drawn += 1
    @win ||= t
    span = t - @win
    return if span < 2.0
    if @logic >= @drawn * 1.3 && @nspeed < 200
      @nspeed += 1
      fs = (NX2.frame_stats rescue nil)
      detail = ""
      if fs && @fs0 && fs[2] > @fs0[2]
        n = (fs[2] - @fs0[2]).to_f
        detail = format(" (of which %.1f ms frame limiter wait, %.1f ms buffer swap)",
                        (fs[0] - @fs0[0]) / 1000.0 / n, (fs[1] - @fs0[1]) / 1000.0 / n)
      end
      # Against the game's own rate: 40 for RPG Maker XP games such as
      # Infinite Fusion, 60 for VX Ace.
      rate = ((Graphics.frame_rate rescue 60) || 60).to_f
      rate = 60.0 if rate <= 0
      NXCompat.log(format("speed: %.1f logic frames/s, %.1f drawn/s (x%.2f of the game's %d fps); per drawn frame %.1f ms drawing%s, %.1f ms game logic",
                          @logic / span, @drawn / span, @logic / span / rate, rate.round,
                          @draw_s * 1000 / @drawn, detail, (span - @draw_s) * 1000 / @drawn))
    end
    @logic = 0
    @drawn = 0
    @draw_s = 0.0
    @win = t
    @fs0 = (NX2.frame_stats rescue nil)
  end
end

# Pokemon Reborn: ZL held = turbo, the speed following how far the trigger
# is pressed (pbDynamicTurbo, called only while it reads above 0). A PC
# trigger passes small values on release, bringing the speed back down;
# the Switch's ZL jumps from full to 0, so the game stayed at full speed.
# On release the game gets pbDynamicTurbo(0.0), its normal speed.
module NXTriggerRelease
  @down = false
  def self.check
    return unless Object.private_method_defined?(:pbDynamicTurbo) || Object.method_defined?(:pbDynamicTurbo)
    v = ::Input::Controller.axes_trigger[0].to_f
    if v > 0.0
      @down = true
    elsif @down
      @down = false
      TOPLEVEL_BINDING.receiver.send(:pbDynamicTurbo, 0.0)
    end
  rescue StandardError
  end
end

# Buffered appends for PBDebug (see NXCompat.fix_debug_log).
module NXDebugLog
  @buf = {}
  @last = 0.0
  @dirs = {}
  def self.add(file, dir, text)
    @dirs[dir] ||= begin
      Dir.mkdir(dir) unless File.exist?(dir)
      true
    rescue StandardError
      true
    end
    (@buf[file] ||= +"") << text
    flush if @buf[file].bytesize > 262_144
  end

  def self.tick
    return if @buf.empty?
    t = Process.clock_gettime(Process::CLOCK_MONOTONIC)
    return if t - @last < 1.0
    @last = t
    flush
  end

  def self.flush
    @buf.each do |file, text|
      File.delete(file) if File.exist?(file) && File.size(file) > 10_000_000
      File.open(file, "ab") { |f| f.write(text) }
    rescue StandardError
      $INTERNAL = false
    end
    @buf.clear
  end
end
at_exit { NXDebugLog.flush rescue nil }

class << Input
  alias_method :nx_speed_input_update, :update
  def update(*args)
    NXFreeze.logic_tick
    nx_speed_input_update(*args)
  end
end

class << Graphics
  alias_method :nx_screen_update, :update
  def update(*args)
    # In an emulated thread: the frame belongs to the game's main code, the
    # thread waits for the next one.
    if (t = NXThreads.current)
      return NXThreads.yield_from(t, 0.0)
    end
    NXReset.check
    NXScreen.check
    NXFreeze.frame
    NXTriggerRelease.check
    NXDebugLog.tick
    if NXQuiet.dropped != @nx_quiet_logged
      @nx_quiet_logged = NXQuiet.dropped
      NXCompat.log("#{@nx_quiet_logged} constant redefinition warnings hidden so far")
    end
    t0 = NXFreeze.now
    ret = nx_screen_update(*args)
    NXFreeze.draw_time(NXFreeze.now - t0) if t0
    NXThreads.tick
    ret
  end
end

# File.rename onto an existing file: Windows replaces it, the Switch's SD
# card refuses (Errno::EEXIST), e.g. for a save written to a temporary file
# first. The old file is set aside until the new one is in place. (The
# game's archive, game:/, already does this itself.)
class << File
  alias_method :nx_compat_rename, :rename
  def rename(from, to)
    nx_compat_rename(from, to)
  rescue Errno::EEXIST, Errno::EACCES
    raise unless File.file?(to) && File.exist?(from) && File.expand_path(from).casecmp(File.expand_path(to)) != 0
    aside = "#{to}.nx2-old"
    File.delete(aside) if File.exist?(aside)
    nx_compat_rename(to, aside)
    begin
      nx_compat_rename(from, to)
    rescue Exception
      nx_compat_rename(aside, to)
      raise
    end
    File.delete(aside)
    0
  end
end

# Thread.new: ruby-nx's Ruby has no threads (NotImplementedError). Games use
# them for loading screens, music fades, timers or Essentials' F12 fix. Each
# Thread.new becomes a Fiber run cooperatively: it starts at once, and runs
# again after each Graphics.update until it gives the hand back (sleep,
# Thread.pass, Graphics.update or Fiber end). A thread that loops without
# any of these blocks the game, as it would block one core on Windows.
module NXThreads
  class Kill < Exception; end

  @live = []
  @current = []
  @native = true
  class << self
    attr_accessor :native
    attr_reader :live

    def current
      @current.last
    end

    def now
      Process.clock_gettime(Process::CLOCK_MONOTONIC)
    end

    def run(t)
      with_current(t) { t.nx_resume }
    end

    def with_current(t)
      @current.push(t)
      yield
    ensure
      @current.pop
    end

    # After each Graphics.update: every thread that is due runs once.
    def tick
      return if @live.empty?
      @live.dup.each { |t| run(t) if t.nx_due? && !@current.include?(t) }
      @live.reject! { |t| !t.alive? }
    end

    def add(t)
      @live << t
    end

    # Waits for the hand back from the running thread (sleep, pass...).
    def yield_from(t, wake)
      t.nx_wake = wake
      Fiber.yield
    end
  end

  class EmuThread
    attr_accessor :nx_wake, :name, :priority, :abort_on_exception, :report_on_exception

    def initialize(args, blk)
      @locals = {}
      @vars = {}
      @nx_wake = 0.0
      @priority = 0
      @report_on_exception = true
      @fiber = Fiber.new do
        begin
          @value = blk.call(*args)
        rescue Kill
        rescue Exception => e
          @error = e
          NXCompat.log("thread failed: #{e.class}: #{e.message}") if @report_on_exception
        ensure
          @done = true
        end
        nil
      end
      NXThreads.add(self)
      NXThreads.run(self)
    end

    def nx_resume
      return if @done || !@fiber.alive?
      @nx_wake = 0.0
      @fiber.resume
    end

    def nx_due?
      !@done && NXThreads.now >= @nx_wake
    end

    def alive?
      !@done
    end

    def status
      return (@error ? nil : false) if @done
      NXThreads.current.equal?(self) ? "run" : (@nx_wake > NXThreads.now ? "sleep" : "run")
    end

    def stop?
      @done || @nx_wake > NXThreads.now
    end

    # From the game's main code: frames go by (Graphics.update runs the
    # threads) until this one ends; from another thread: it gives the hand.
    def join(limit = nil)
      deadline = limit && NXThreads.now + limit
      until @done
        return nil if deadline && NXThreads.now >= deadline
        if (t = NXThreads.current)
          NXThreads.yield_from(t, 0.0)
        else
          Graphics.update
        end
      end
      raise @error if @error
      self
    end

    def value
      join
      @value
    end

    def kill
      return self if @done
      raise Kill if NXThreads.current.equal?(self)
      if @fiber.alive?
        begin
          NXThreads.with_current(self) { @fiber.raise(Kill) }
        rescue Kill, FiberError
        end
      end
      @done = true
      self
    end
    alias exit kill
    alias terminate kill

    def wakeup
      @nx_wake = 0.0
      self
    end
    alias run wakeup

    def [](k)
      @locals[k.to_sym]
    end

    def []=(k, v)
      @locals[k.to_sym] = v
    end

    def key?(k)
      @locals.key?(k.to_sym)
    end

    def keys
      @locals.keys
    end

    def thread_variable_get(k)
      @vars[k.to_sym]
    end

    def thread_variable_set(k, v)
      @vars[k.to_sym] = v
    end

    def backtrace(*)
      nil
    end

    def inspect
      "#<Thread(NX2 fiber):#{object_id} #{status || 'dead'}>"
    end
    alias to_s inspect
  end
end

class << Thread
  alias_method :nx_compat_new, :new
  alias_method :nx_compat_current, :current

  def new(*args, &blk)
    raise ThreadError, "must be called with a block" unless blk
    if NXThreads.native
      begin
        return nx_compat_new(*args, &blk)
      rescue NotImplementedError
        raise unless defined?(Fiber)
        NXThreads.native = false
        NXCompat.log("no native threads: Thread.new runs as fibers")
      end
    end
    NXThreads::EmuThread.new(args, blk)
  end
  alias_method :start, :new
  alias_method :fork, :new

  def current
    NXThreads.current || nx_compat_current
  end

  def pass
    t = NXThreads.current
    t ? NXThreads.yield_from(t, 0.0) : nil
  end
end

module Kernel
  alias_method :nx_compat_sleep, :sleep
  private :nx_compat_sleep
  def sleep(*args)
    t = NXThreads.current
    return nx_compat_sleep(*args) unless t
    start = NXThreads.now
    secs = args.empty? || args[0].nil? ? Float::INFINITY : args[0].to_f
    NXThreads.yield_from(t, start + secs)
    (NXThreads.now - start).round
  end
  private :sleep
end

# The Switch runs no other programs. system, spawn and `cmd` answer as for a
# command that does not exist (nil, Errno::ENOENT): Pokemon Rejuvenation
# checks `system("which spd-say")` on Linux, took the stub's answer for a
# screen reader, and restarted a speech thread for every line of text
# (1152 failures in one battle, 15 fps).
module Kernel
  def system(*a)
    NXCompat.log("system(#{a.first.inspect}): no processes on the Switch") if NXCompat.respond_to?(:log)
    nil
  end
  def spawn(*a)
    raise Errno::ENOENT, a.first.to_s
  end
  def `(cmd)
    raise Errno::ENOENT, cmd.to_s
  end
  private :system, :spawn, :`
end
module Process
  def self.spawn(*a)
    raise Errno::ENOENT, a.first.to_s
  end
end
# IO.popen (Pokemon Realidea copies text to the Windows clipboard through
# `IO.popen('clip', 'w')`, no rescue): pipes fail with ENOSYS here and the
# game stopped. The command gets an empty stream instead: what is written
# goes nowhere, reading gives nothing.
class << IO
  def popen(*a)
    cmd = a.find { |x| x.is_a?(String) || x.is_a?(Array) }
    NXCompat.log("IO.popen(#{cmd.inspect}): no programs on the Switch, empty stream")
    require "stringio" unless defined?(::StringIO)
    io = ::StringIO.new(+"")
    return io unless block_given?
    yield io
  end
end

# Mutex and Queue between emulated threads: waiting gives the hand to the
# others instead of deadlocking the only real thread.
class Mutex
  alias_method :nx_compat_lock, :lock
  def lock
    return nx_compat_lock if NXThreads.live.empty?
    until try_lock
      if (t = NXThreads.current)
        NXThreads.yield_from(t, 0.0)
      else
        NXThreads.tick
      end
    end
    self
  end

  def synchronize
    lock
    begin
      yield
    ensure
      unlock if owned?
    end
  end
end

class Thread::Queue
  alias_method :nx_compat_pop, :pop
  def pop(non_block = false, timeout: nil)
    return nx_compat_pop(non_block, timeout: timeout) if non_block || !empty? || NXThreads.live.empty?
    deadline = timeout && NXThreads.now + timeout
    while empty?
      return nil if deadline && NXThreads.now >= deadline
      if (t = NXThreads.current)
        NXThreads.yield_from(t, 0.0)
      else
        Graphics.update
      end
    end
    nx_compat_pop(false)
  end
  alias_method :shift, :pop
  alias_method :deq, :pop
end

# Object#id, Ruby 1.8's old name for object_id, removed since: Xenoverse
# logs "PBMoves.getName(user.lastMoveUsed.id)" on an Integer when Life Orb
# triggers, a NoMethodError box in battle. Answered through method_missing
# (not a real method: respond_to?(:id) stays as Ruby 3 has it) and only for
# Ruby 1.8 games.
# Object#type (the object's class) and String#each (its lines) went the
# same way, answered alike.
# A String that indexes bytes as Ruby 1.8 did: s[i] the Integer byte,
# s[i] = n stores it. Other forms ([i, len], ranges) stay String's.
class NXByteString < String
  def [](*a)
    a.size == 1 && a[0].is_a?(Integer) ? getbyte(a[0]) : super
  end

  def []=(*a)
    return super unless a.size == 2 && a[0].is_a?(Integer) && a[1].is_a?(Integer)
    setbyte(a[0], a[1] & 0xff)
  end
end

module NXObjectId
  def method_missing(name, *args, &blk)
    if args.empty? && !NXCompat.ruby3_game?
      return object_id if name == :id && !blk
      return self.class if name == :type && !blk
      return each_line(&blk) if name == :each && is_a?(String)
    end
    super
  end
end
Object.include(NXObjectId)

# Other Ruby 1.8 methods old games call, absent from Ruby 3 (no Ruby 3
# method of the same name to clash with):
# - Thread.critical / critical= (Pokemon Uranium's WeakRef and Audio): no
#   thread switch can happen mid-Ruby-code here anyway; the flag is kept.
# - Array#nitems, the number of non-nil elements (Uranium's PC boxes).
unless Thread.respond_to?(:critical)
  class << Thread
    def critical
      @nx_critical || false
    end

    def critical=(v)
      @nx_critical = v ? true : false
    end
  end
end

class Array
  unless method_defined?(:nitems)
    def nitems
      count { |x| !x.nil? }
    end
  end
end

# Ruby 1.8 regexps written byte by byte for UTF-8 text (Pokemon Uranium's
# CJK Utilities: /\xef\xbc[\x90-\x99]/ for full-width digits), which Ruby
# 3 refuses to compile ("too short escaped multibyte character"), or
# compiles as binary regexps that raise Encoding::CompatibilityError on the
# first accented message. The game's scripts are rewritten as they load
# (NXCompat.fix_script, called by binding-mri.cpp): a literal made only of
# byte escapes becomes the class of the UTF-8 characters it matched; one
# that still does not compile gets its lone \x80-\xFF escapes as the same
# code points (control-character ranges); /.../n with #{} loses its n.
module NXRegexFix
  # Regexp literals: after an operator/keyword (not a division), body may
  # hold escapes and [...] classes containing "/".
  LIT = Regexp.new('(?<pre>(?:[=(,|&!~{\\[;?:]|\\bwhen|\\bthen|\\breturn|\\bif|\\bunless|\\band|\\bor|\\bnot)\\s*)/(?<body>(?:\\\\.|\\[(?:\\\\.|[^\\]\\\\\\n])*\\]|[^/\\\\\\n\\[])+)/(?<flags>[mixneus]*)')

  LITB = Regexp.new(LIT.source, Regexp::NOENCODING)

  # body made only of \xHH bytes, [..] byte classes, (?:..) groups and |:
  # the UTF-8 characters it matches, as a character class. nil otherwise.
  def self.convert(body)
    @s = body; @i = 0
    alts = parse_alt
    return nil if !alts || @i != @s.size
    cps = []
    alts.each do |seq|
      return nil if seq.size > 4
      combos = seq.inject(1) { |n, set| n * set.size }
      return nil if combos > 300_000
      prod = [[]]
      seq.each { |set| prod = prod.flat_map { |p| set.map { |b| p + [b] } } }
      prod.each do |bytes|
        str = bytes.pack("C*").force_encoding("UTF-8")
        next unless str.valid_encoding? && str.length == 1
        cps << str.ord
      end
    end
    return nil if cps.empty?
    cps.sort!.uniq!
    ranges = []
    cps.each { |c| ranges.last && ranges.last[1] == c - 1 ? ranges.last[1] = c : ranges << [c, c] }
    "(?:[" + ranges.map { |a, b| a == b ? format("\\u{%x}", a) : format("\\u{%x}-\\u{%x}", a, b) }.join + "])"
  end

  # alternatives: array of sequences; sequence: array of byte sets
  def self.parse_alt
    alts = []
    loop do
      seqs = parse_seq or return nil
      alts.concat(seqs)
      break unless @s[@i] == "|"
      @i += 1
    end
    alts
  end

  # a sequence may contain groups: returns the expanded list of sequences
  def self.parse_seq
    seqs = [[]]
    while @i < @s.size && @s[@i] != "|" && @s[@i] != ")"
      if @s[@i, 3] == "(?:"
        @i += 3
        inner = parse_alt or return nil
        return nil unless @s[@i] == ")"
        @i += 1
        seqs = seqs.flat_map { |q| inner.map { |r| q + r } }
      elsif @s[@i] == "["
        set = parse_class or return nil
        seqs.each { |q| q << set }
      elsif (b = parse_byte)
        seqs.each { |q| q << [b] }
      else
        return nil
      end
      return nil if seqs.size > 64
    end
    seqs
  end

  def self.parse_byte
    if @s[@i, 2] =~ /\A\\x\z/ && @s[@i + 2, 2] =~ /\A\h\h\z/
      @i += 4
      return @s[@i - 2, 2].hex
    end
    nil
  end

  def self.parse_class
    @i += 1
    set = []
    while @s[@i] != "]"
      a = parse_byte or return nil
      if @s[@i] == "-"
        @i += 1
        b = parse_byte or return nil
        set.concat((a..b).to_a)
      else
        set << a
      end
    end
    @i += 1
    set.uniq
  end

  def self.compiles?(lit)
    RubyVM::InstructionSequence.compile(lit)
    true
  rescue SyntaxError
    false
  end

  # \xHH >= 0x80 written alone (control-character ranges in classes): the
  # Unicode code point of the same number.
  def self.as_codepoints(body)
    body.gsub(/\\x([89a-fA-F]\h)/) { format("\\u%04X", $1.hex) }
  end

  def self.fix(src)
    return [src, 0] unless src.include?("/")
    n = 0
    enc = src.encoding
    out = src.b.gsub(LITB) do
      m = $~
      body, flags = m[:body], m[:flags]
      if body =~ /\\x[89a-fA-F]\h/
        if (c = convert(body))
          n += 1
          "#{m[:pre]}/#{c}/#{flags.delete("n")}"
        elsif compiles?("/#{body}/#{flags}")
          m[0]
        elsif compiles?("/#{as_codepoints(body)}/#{flags.delete("n")}")
          n += 1
          "#{m[:pre]}/#{as_codepoints(body)}/#{flags.delete("n")}"
        else
          m[0]
        end
      elsif flags.include?("n") && body.include?('#{')
        n += 1
        "#{m[:pre]}/#{body}/#{flags.delete("n")}"
      else
        m[0]
      end
    end
    [n > 0 ? out.force_encoding(enc) : src, n]
  end
end

# Ruby 1.8 allowed `when 2: stmt`; Ruby 1.9 removed the colon form, `then`
# is needed (Pokemon Project Revival's contest scripts: 146 of them). Rewrites the colon that ends the condition
# of a `when` line: the first ':' outside strings and brackets, not part of
# '::' or of a :symbol, with no ternary '?' before it on the line.
module NXWhenFix
  LINE = /\A([ \t]*when[ \t]+)(.*)\z/mn

  def self.fix(src)
    # Bytes: every character looked at is ASCII, and old scripts are not
    # always valid UTF-8 (Latin-1 text).
    enc = src.encoding
    bin = src.b
    return [src, 0] unless bin.match?(/^[ \t]*when\b/)
    n = 0
    out = bin.each_line.map do |line|
      m = LINE.match(line)
      next line unless m
      head, rest = m[1], m[2]
      i = colon_at(rest)
      next line unless i
      n += 1
      head + rest[0...i] + " then" + rest[(i + 1)..]
    end.join
    return [src, 0] if n == 0
    [out.force_encoding(enc), n]
  end

  # Index in s of the `when` condition's colon, or nil.
  def self.colon_at(s)
    depth = 0
    quote = nil
    i = 0
    while i < s.length
      c = s[i]
      if quote
        if c == "\\" then i += 1
        elsif c == quote then quote = nil
        end
      else
        case c
        when '"', "'", "`" then quote = c
        when "#" then return nil                 # comment: no colon form here
        when "(", "[", "{" then depth += 1
        when ")", "]", "}" then depth -= 1
        when "?" then return nil if depth == 0   # ternary (or ?x literal): leave alone
        when ":"
          prev = i > 0 ? s[i - 1] : " "
          nxt = s[i + 1] || "\n"
          if nxt == ":"
            i += 2                                # '::'
            next
          end
          return i if depth == 0 && prev !~ /[\s:]/ && nxt =~ /[\s]/
        end
      end
      i += 1
    end
    nil
  end
end

module NXCompat
  # `io.read(1)[0]` was the byte as an Integer in Ruby 1.8, a one-character
  # String in Ruby 3 (Uranium's OGG length reader then fails with
  # "undefined method `times' for String" after the title screen).
  READ_BYTE = /\.read\(1\)\[0\]/

  # Accents saved as Windows-1252 bytes in a UTF-8 script (Pokemon Zeta's
  # "Pok\xE9mon" in PokemonOrgBattleRules): invalid UTF-8, which made every
  # regexp test on the script raise (no fix applied to it) and showed as a
  # broken character. Each invalid byte is read as Windows-1252.
  def self.scrub_cp1252(name, src)
    return src if src.valid_encoding?
    n = 0
    out = src.scrub do |b|
      n += 1
      b.dup.force_encoding("Windows-1252").encode("UTF-8", invalid: :replace, undef: :replace)
    end
    log("script #{name}: #{n} Windows-1252 bytes read as UTF-8")
    out
  end

  # Called by binding-mri.cpp when Ruby 3 refuses to parse a script (before
  # any of it runs): the rewritten script, or nil. Ruby 1.8 parsed `break`
  # and `next` outside a loop and failed only when they ran (Pokemon Zeta's
  # Thunder Fang: `break if !opponent.pbCanParalyze?`, meant to skip the
  # paralysis); here they leave the method, as `return`.
  JUMP_ERR = /:(\d+): Invalid (break|next)/
  # `retry` outside a rescue (Pokemon Opalo's load screen, inside `loop do`):
  # Ruby 1.8 restarted the block's method call, i.e. the loop; `next` does
  # the same for a loop (and, outside one, becomes return on the next try).
  RETRY_ERR = /:(\d+): Invalid retry/
  # An integer followed by a lone dot at the end of a line, before a keyword
  # line (Pokemon Sage: `@battle.weatherduration=0.` then `elsif`): Ruby 1.8
  # read the number; Ruby 3 calls the next line as a method of it.
  TRAILING_DOT = /(?<=[=\s(,])(\d+)\.[ \t]*(?=\r?\n[ \t]*(?:elsif|else|end|when|ensure|rescue)\b)/

  def self.fix_syntax(name, src, message)
    if (r = message.to_s.scan(RETRY_ERR)).any?
      rows = src.split("\n", -1)
      n = 0
      r.each do |(num)|
        i = num.to_i - 1
        next unless rows[i] && rows[i] =~ /\bretry\b/
        rows[i] = rows[i].sub(/\bretry\b/, "next")
        n += 1
      end
      if n > 0
        log("script #{name}: #{n} Ruby 1.8 retry outside a rescue turned into next")
        return rows.join("\n")
      end
    end
    if src.match?(TRAILING_DOT)
      n = src.scan(TRAILING_DOT).size
      log("script #{name}: #{n} Ruby 1.8 numbers ending in a dot (0.) read as integers")
      return src.gsub(TRAILING_DOT, '\1')
    end
    lines = message.to_s.scan(JUMP_ERR)
    return nil if lines.empty?
    rows = src.split("\n", -1)
    n = 0
    lines.each do |num, word|
      i = num.to_i - 1
      next unless rows[i] && rows[i] =~ /\b#{word}\b/
      rows[i] = rows[i].sub(/\b#{word}\b/, "return")
      n += 1
    end
    return nil if n == 0
    log("script #{name}: #{n} Ruby 1.8 break/next outside a loop turned into return")
    rows.join("\n")
  rescue Exception
    nil
  end

  def self.fix_script(name, src)
    src = scrub_cp1252(name, src)
    return src if ruby3_game?
    if src.match?(READ_BYTE)
      n = src.scan(READ_BYTE).size
      src = src.gsub(READ_BYTE, ".read(1).getbyte(0)")
      log("script #{name}: #{n} read(1)[0] byte reads fixed")
    end
    src, n = NXWhenFix.fix(src)
    log("script #{name}: #{n} Ruby 1.8 `when x:` turned into `when x then`") if n > 0
    return src unless src.include?("\\x") || src.include?("/n")
    out, n = NXRegexFix.fix(src)
    log("script #{name}: #{n} Ruby 1.8 regexps converted") if n > 0
    out
  rescue Exception => e
    log("script #{name}: regexp conversion failed (#{e.class})")
    src
  end
end

# Libraries Windows games require that this Ruby doesn't have. A LoadError
# is a ScriptError, which the games' `rescue` misses (Pokemon Reborn's
# script loader then stopped on `require 'socket'`). Only when the game has
# not defined the library's classes itself (Pokemon Insurgence makes its own
# TCPSocket and rescues the LoadError):
# - socket: sockets that fail at once as when offline (Errno::ENETUNREACH,
#   which Reborn's online menu rescues: "Server is not online...");
# - discord (Reborn's Discord Rich Presence, a Windows .so): a module whose
#   calls do nothing;
# - rubygems, which needs rbconfig (absent): Gem::Version alone, from the
#   game's own stdlib (Reborn compares version strings with it);
# - io/wait (Tectonic): IO#nread and #ready?, answering that nothing waits.
#
# Games that add relative folders to $: (Pokemon Reborn: 'stdlib', 'gems')
# couldn't load from them: the game's files are under game:/ (nx_gamefs.c),
# which Ruby's load path code doesn't take as an absolute path, while plain
# File calls find them. The file is then looked for in those folders here
# and loaded as require would (once, recorded in $LOADED_FEATURES); a
# require_relative from such a file is resolved against its folder.
module NXRequire
  def require(name)
    r = super
    NXCompat.complete_ext(name.to_s)
    r
  rescue LoadError
    # Libraries replaced here first: the game's own copies (Reborn's
    # stdlib/rubygems.rb, socket.rb) need what this Ruby lacks (rbconfig,
    # the socket extension).
    return true if NXCompat.require_fallback(name.to_s)
    r = NXCompat.require_from_relative_paths(name.to_s)
    raise if r.nil?
    r
  end

  # As Ruby's: the path is taken from the calling file's folder.
  def require_relative(name)
    dir = File.dirname(caller_locations(1, 1)&.first&.path.to_s)
    begin
      require(File.expand_path(name.to_s, dir))
    rescue LoadError
      r = NXCompat.load_rb(File.join(dir, name.to_s))
      raise if r.nil?
      r
    end
  end
end

module NXCompat
  @stubs = {}
  @rel_loaded = {}
  @rel_diag = false

  # true/false as require answers, nil when the file isn't found.
  # ruby-nx links pathname and monitor statically under the library's own
  # name, C part only: `require 'pathname'` succeeded without Pathname#parent
  # (Pokemon Rejuvenation's New Game: "undefined method `parent' for an
  # instance of Pathname", even with its own stdlib/pathname.rb, which Ruby
  # never reached). Their Ruby halves, Ruby 3.3's own (switch/stdlib), are
  # written beside the preloads and loaded after the C part.
  EXT_RUBY_HALF = {
    "pathname" => -> { defined?(::Pathname) && !::Pathname.method_defined?(:parent) },
    "monitor" => -> { defined?(::Monitor) && !defined?(::MonitorMixin) },
  }
  STDLIB_DIR = "sdmc:/mkxp/system/nx2/stdlib"

  def self.complete_ext(name)
    lib = name.sub(/\.rb\z/, "")
    missing = EXT_RUBY_HALF[lib]
    return unless missing && missing.call
    path = "#{STDLIB_DIR}/#{lib}.rb"
    return log("require '#{lib}': Ruby half missing and #{path} absent") unless File.file?(path)
    eval(File.read(path), TOPLEVEL_BINDING, path)
    log("require '#{lib}': Ruby half loaded from #{path}")
  end

  def self.load_rb(path)
    path = path.end_with?(".rb") ? path : path + ".rb"
    path = path.sub(%r{\A\./}, "")
    return nil unless File.file?(path)
    return false if @rel_loaded[path]
    @rel_loaded[path] = true
    $LOADED_FEATURES << path
    begin
      eval(File.read(path), TOPLEVEL_BINDING, path)
    rescue Exception
      # As require: a file that fails to load isn't counted as loaded.
      @rel_loaded.delete(path)
      $LOADED_FEATURES.delete(path)
      raise
    end
    log("loaded #{path} from the game's folder (Ruby's own lookup missed it)")
    true
  end

  def self.require_from_relative_paths(name)
    return nil if name.start_with?("/") || name.include?(":")
    unless @rel_diag
      @rel_diag = true
      log("load path lookup: Dir.pwd=#{(Dir.pwd rescue '?').inspect}, expand_path('stdlib')=#{(File.expand_path('stdlib') rescue $!.class).inspect}")
    end
    $LOAD_PATH.each do |dir|
      d = dir.to_s
      next if d.start_with?("/") || d.include?(":")
      r = load_rb(File.join(d, name))
      return r unless r.nil?
    end
    nil
  end

  def self.require_fallback(name)
    lib = File.basename(name, ".rb")
    return true if @stubs[lib]
    ok = case lib
         when "socket" then offline_sockets
         when "discord" then discord_stub
         when "rubygems" then gem_version_only
         when "wait" then name.to_s.sub(/\.rb\z/, "") == "io/wait" && io_wait_stub
         else false
         end
    if ok
      @stubs[lib] = true
      log("require '#{name}': #{ok}")
    end
    ok ? true : false
  end

  def self.offline_sockets
    return false if defined?(::BasicSocket) || defined?(::TCPSocket) || defined?(::Socket)
    err = Errno.const_defined?(:ENETUNREACH) ? Errno::ENETUNREACH : Errno::EIO
    Object.const_set(:SocketError, Class.new(StandardError)) unless defined?(::SocketError)
    basic = Class.new(::IO)
    basic.define_singleton_method(:new) { |*| raise err, "no network on the Switch build" }
    basic.define_singleton_method(:open) { |*| raise err, "no network on the Switch build" }
    Object.const_set(:BasicSocket, basic)
    Object.const_set(:IPSocket, Class.new(basic))
    Object.const_set(:TCPSocket, Class.new(::IPSocket))
    Object.const_set(:TCPServer, Class.new(::TCPSocket))
    Object.const_set(:UDPSocket, Class.new(::IPSocket))
    Object.const_set(:Socket, Class.new(basic))
    ::Socket.define_singleton_method(:gethostname) { "switch" }
    "offline sockets (connections fail as without network)"
  end

  # io/wait (Pokemon Tectonic's Chasm Cable Club, online battles): only
  # IO#nread / #ready? are missing from this Ruby (wait_readable is in IO
  # itself); no socket ever connects here, nothing is waiting to be read.
  def self.io_wait_stub
    ::IO.send(:define_method, :nread) { 0 } unless ::IO.method_defined?(:nread)
    ::IO.send(:define_method, :ready?) { nil } unless ::IO.method_defined?(:ready?)
    "IO#nread / #ready? (nothing to read)"
  end

  def self.discord_stub
    return false if defined?(::Discord)
    mod = Module.new
    mod.define_singleton_method(:method_missing) { |*| nil }
    mod.define_singleton_method(:respond_to_missing?) { |*| true }
    Object.const_set(:Discord, mod)
    "Discord stub (no rich presence)"
  end

  def self.gem_version_only
    return "Gem::Version already there" if defined?(::Gem::Version)
    Object.const_set(:Gem, Module.new) unless defined?(::Gem)
    begin
      require "rubygems/version"
    rescue LoadError
      return false
    end
    defined?(::Gem::Version) ? "Gem::Version only (no rbconfig for full rubygems)" : false
  end
end
::Kernel.prepend(NXRequire)

# Pokemon Reborn's mkxp-z build plays every sound effect through
# Audio.se_play_position(name, volume, pitch, x, y, z) (sounds placed around
# the player), which upstream mkxp-z doesn't have: here the sound plays
# unplaced, as Reborn itself does on JoiPlay.
if defined?(::Audio) && !::Audio.respond_to?(:se_play_position) && ::Audio.respond_to?(:se_play)
  module ::Audio
    def self.se_play_position(name, volume = 100, pitch = 100, *_position)
      se_play(name, volume, pitch)
    end
  end
end

# Reborn's build also has TilemapUtils.updateAutoTiles (one shared autotile
# animation step per frame, called from Scene_Map). Upstream's Tilemap
# animates its own autotiles in Tilemap#update, which Reborn still calls, so
# the step is a no-op here, as on JoiPlay.
unless defined?(::TilemapUtils)
  module ::TilemapUtils
    def self.updateAutoTiles; end
    def self.method_missing(*) = nil
    def self.respond_to_missing?(*) = true
  end
end

# DLLs some games load through Win32API that have no Switch equivalent.
# Pokemon Uranium (Nuri Yuri's scripts) raises LoadError unless "RGSS
# Linker.dll" initialises, then loads "RGSS FmodEx.dll" through it and plays
# its music through the FmodEx module the DLL defines: simulated here, with
# FmodEx's calls going to mkxp-z's own Audio functions. DLL names that are
# not valid Ruby constants ("RGSS Linker", "./rubyscreen") made
# win32_wrap.rb raise NameError: they answer 0 instead, as unknown ones do.
module NXFmod
  SOUND = Object.new
  def SOUND.set_loop_points(*) nil end
  def SOUND.method_missing(*) nil end
  def SOUND.respond_to_missing?(*) true end

  def self.install
    return if Object.const_defined?(:FmodEx)
    mod = Module.new
    mod.define_singleton_method(:init) { |*| true }
    %i[bgm_play bgm_fade bgm_stop bgs_play bgs_fade bgs_stop me_play me_fade me_stop se_play se_stop].each do |m|
      next unless ::Audio.respond_to?(m)
      orig = ::Audio.method(m)
      mod.define_singleton_method(m) { |*a| orig.call(*a); SOUND }
    end
    mod.define_singleton_method(:method_missing) { |*| nil }
    mod.define_singleton_method(:respond_to_missing?) { |*| true }
    Object.const_set(:FmodEx, mod)
    NXCompat.log("FmodEx simulated (music through mkxp-z's Audio)")
  end
end

# Hooked on Win32API.new, not on #initialize: win32_wrap.rb and
# kgl2_wrap.rb alias #initialize after this file runs, and an alias taken
# under a prepended module calls back into it (endless recursion).
class NXFakeWin32
  def initialize(f)
    @f = f
  end

  def call(*args)
    @f.call(*args)
  end
  alias_method :Call, :call
end

# XInput, for games that read the gamepad through xinput1_3.dll (Pokemon
# Uranium replaces RPG Maker's Input module with its own keyboard and
# XInput code, so mkxp-z's Input and the Switch buttons went unread).
# XInputGetState is answered from the Switch controller as mkxp-z sees it,
# laid out as an Xbox pad: Switch A/B/X/Y on XInput A/B/X/Y (as mkxp-z's
# own bindings: confirm stays on A), L/R as the shoulders, ZL/ZR as the
# triggers, + / - as Start / Back. mkxp-z's native Input.update, which
# such games no longer call, runs once per frame from here.
module NXPad
  # SDL controller button index => XInput wButtons bit
  BITS = { 0 => 0x1000, 1 => 0x2000, 2 => 0x4000, 3 => 0x8000, 4 => 0x0020,
           6 => 0x0010, 7 => 0x0040, 8 => 0x0080, 9 => 0x0100, 10 => 0x0200,
           11 => 0x0001, 12 => 0x0002, 13 => 0x0004, 14 => 0x0008 }
  @packet = 0
  @used = false
  def self.used? = @used

  def self.axis(v)
    [[(v * 32767).round, 32767].min, -32768].max
  end

  def self.get_state(pad, buf)
    return 1167 unless pad.to_i == 0 # ERROR_DEVICE_NOT_CONNECTED
    @used = true
    NXPadKeys.refresh
    c = ::Input::Controller
    return 1167 unless c.connected?
    states = c.raw_button_states
    buttons = 0
    BITS.each { |i, bit| buttons |= bit if states[i] }
    ax = c.raw_axes
    lx, ly, rx, ry, lt, rt = ax.map { |v| v.to_f } + [0.0] * [6 - ax.size, 0].max
    @packet += 1
    data = [@packet, buttons, (lt.clamp(0, 1) * 255).round, (rt.clamp(0, 1) * 255).round,
            axis(lx), axis(-ly), axis(rx), axis(-ry)].pack("LSCCssss")
    buf[0, data.bytesize] = data if buf.is_a?(String) && buf.bytesize >= data.bytesize
    0
  rescue StandardError
    1167
  end
end

# Keyboard keys for the Switch buttons, for games that read the keyboard
# through Win32API (GetAsyncKeyState, GetKeyState): Essentials v16-v18
# replaces RPG Maker's Input with its own key reads (Project Revival), so
# neither the buttons nor mkxp-z's Input.update reached it. Each of
# mkxp-z's Input buttons, as the Switch bindings set them, presses one key
# that Essentials binds to the same button: confirm on Enter, cancel on
# Esc, A on Z, L / R on Page Up / Down. Keys that type nothing in text
# entry. The game's own Input.update no longer runs mkxp-z's: it runs
# once per frame from here.
module NXPadKeys
  UPDATE = ::Input.method(:update)
  PRESS = ::Input.method(:press?)
  KEYS = [[::Input::DOWN, :DOWN], [::Input::LEFT, :LEFT], [::Input::RIGHT, :RIGHT],
          [::Input::UP, :UP], [::Input::C, :RETURN], [::Input::B, :ESCAPE],
          [::Input::A, :Z], [::Input::L, :PAGEUP], [::Input::R, :PAGEDOWN],
          [::Input::F5, :F5]]
  @frame = nil
  @cframe = nil
  @src = nil
  @out = nil

  # mkxp-z's Input.update, once per frame, when the game's replaced it.
  # True when it ran now.
  def self.refresh
    return false if ::Input.method(:update) == UPDATE
    f = (Graphics.frame_count rescue nil)
    return false if f == @frame
    @frame = f
    UPDATE.call
    true
  end

  def self.merge(states)
    # A game that reads the pad through XInput (Uranium) has it there.
    return states if !states.is_a?(Array) || NXPad.used?
    $win32KeyStates = states = ::Input.raw_key_states if refresh
    f = (Graphics.frame_count rescue nil)
    return @out if states.equal?(@src) && f == @cframe
    out = states
    KEYS.each do |btn, key|
      next unless PRESS.call(btn)
      out = out.dup if out.equal?(states)
      out[Scancodes::SDL[key]] = true
    end
    @src, @out, @cframe = states, out, f
    out
  rescue StandardError
    states
  end
end

# A game that presses F12 itself through keybd_event to restart RPG Maker
# within the same program (Pocket Mirror's "Clear Memory": it saves to
# Quick_Save, presses F12, and its next first scene, told by a global
# variable, loads it back). The Switch's F12 relaunches the whole NRO
# (nx2_restart), which loses that variable: the player was back at the
# title. Here the next Graphics.update raises RGSSReset as RGSS does on F12:
# rgss_main runs its block again, scripts and globals kept.
module NXReset
  @pending = false

  def self.request
    @pending = true
  end

  def self.check
    return unless @pending
    @pending = false
    NXCompat.log("F12 pressed by the game: in-process reset")
    raise(defined?(::RGSSReset) ? ::RGSSReset : ::Reset)
  end
end

module NXWin32
  FAKE = {
    "rgss linker:rgsslinker_initialize" => ->(*) { 1 },
    "rgss fmodex:init_fmodex" => ->(*) { NXFmod.install; 0 },
    # Essentials v16-v18 reads keys only while its window is in front and
    # belongs to its thread (pbSameThread): one window, one thread here.
    # GetForegroundWindow answered 0 and no key worked (Project Revival).
    "user32:getforegroundwindow" => ->(*) { 1 },
    "user32:getwindowthreadprocessid" => ->(*) { 1 },
    "kernel32:getcurrentthreadid" => ->(*) { 1 },
    # Essentials' pbFindRgssWindow (Pokemon Empyrean, SetWindowText during
    # pbCompileAllData) raised "Can't find RGSS player window" at startup:
    # the game window is found once (handle 1, thread 1), then no other.
    "user32:findwindowex" => ->(_parent = 0, after = 0, cls = nil, *) {
      after.to_i == 0 && cls.to_s.start_with?("RGSS Player") ? 1 : 0
    },
    "user32:findwindow" => ->(cls = nil, *) { cls.to_s.start_with?("RGSS Player") ? 1 : 0 },
    # The window title, which Essentials' data loading updates for each map
    # ("Loading: 42%", 788 calls in Pokemon Empyrean): each call wrote a line
    # to mkxp-err.log on the SD card. No title here: answered 1, unlogged.
    "user32:setwindowtext" => ->(*) { 1 },
    # Essentials' pbBatteryLow?, on every frame of the map: through
    # win32_wrap.rb, each call wrote a line to mkxp-err.log on the SD card.
    # 0: no power status, the game sees no low battery.
    "kernel32:getsystempowerstatus" => ->(*) { 0 },
    # A game pressing F12 itself (keybd_event): NXReset. Other keys do
    # nothing (Alt+Enter, full screen: always full screen here).
    "user32:keybd_event" => ->(vk = 0, _scan = 0, flags = 0, *) {
      NXReset.request if vk.to_i == 0x7B && (flags.to_i & 2) == 0
      0
    },
    # Pokemon Uakitite's minigame anti-cheat (WindowFocus.game_in_focus?, on
    # every frame) compares the foreground window's program with its own:
    # answered 0, the paths were nil and the player was thrown out of the
    # minigame as a cheater. One process, one program here.
    "kernel32:openprocess" => ->(*) { 1 },
    "kernel32:closehandle" => ->(*) { 1 },
    "psapi:getmodulefilenameex" => ->(_proc = 0, _mod = 0, buf = nil, size = 0, *) { NXWin32.exe_path(buf, size) },
    "kernel32:getmodulefilename" => ->(_mod = 0, buf = nil, size = 0, *) { NXWin32.exe_path(buf, size) },
  }
  EXE_PATH = "C:\\Game\\Game.exe"
  # Writes the program path into a game's buffer (a String), as Windows does.
  def self.exe_path(buf, size)
    return 0 unless buf.is_a?(String) && !buf.frozen?
    n = [EXE_PATH.bytesize, size.to_i - 1, buf.bytesize - 1].min
    return 0 if n <= 0
    buf[0, n + 1] = EXE_PATH.byteslice(0, n) + "\0"
    n
  end
  @simulated = {}
  def self.simulated = @simulated
  %w[xinput1_3 xinput1_4 xinput9_1_0].each do |dll|
    FAKE["#{dll}:xinputgetstate"] = ->(pad = 0, buf = nil, *) { NXPad.get_state(pad, buf) }
    FAKE["#{dll}:xinputsetstate"] = ->(*) { 0 }
  end
  %w[findwindowex findwindow setwindowtext].each { |f| FAKE["user32:#{f}a"] = FAKE["user32:#{f}"] }
  FAKE["kernel32:getmodulefilenamea"] = FAKE["kernel32:getmodulefilename"]
  FAKE["psapi:getmodulefilenameexa"] = FAKE["psapi:getmodulefilenameex"]

  # A game that wraps Win32API.new itself with `alias_method :x, :new` in
  # its singleton class (Pokemon Insurgence 2.0.3's Platform layer) aliases
  # this method: its x then runs this method again, whose super runs the
  # game's new again, endlessly ("stack level too deep", then the game
  # closed with "exception reentered"). Called again from inside itself,
  # this method builds the object directly, as Class#new does.
  CLASS_NEW = ::Class.instance_method(:new)

  def new(dll, func, *rest, &blk)
    return CLASS_NEW.bind_call(self, dll, func, *rest, &blk) if Thread.current[:nx_win32_new]
    key = "#{File.basename(dll.to_s).sub(/\.dll\z/i, "")}:#{func}".downcase
    if (f = FAKE[key])
      NXCompat.log("Win32API #{dll}:#{func} simulated") unless NXWin32.simulated[key]
      NXWin32.simulated[key] = true
      return NXFakeWin32.new(f)
    end
    begin
      Thread.current[:nx_win32_new] = true
      super
    rescue NameError => e
      raise if e.is_a?(NoMethodError)
      NXCompat.log("Win32API #{dll}:#{func} unavailable, answers 0")
      NXFakeWin32.new(->(*) { 0 })
    ensure
      Thread.current[:nx_win32_new] = false
    end
  end
end
Win32API.singleton_class.prepend(NXWin32) if defined?(Win32API)

# Essentials up to v17 load Data/PkmnAnimations.rxdata again for every move
# and common animation (pbAnimation, pbCommonAnimation): 1.5 MB in Pokemon
# Zeta, 130-160 ms each time on the Switch, a stutter (40 -> 35 fps) at each
# attack. The loaded list is kept and served again; save_data to that file
# (the game's animation editor) drops it.
module NXAnimCache
  PATH = %r{\A(?:\./)?Data/PkmnAnimations\.r[xv]data\z}i
  class << self
    attr_accessor :path, :data
  end
end
module Kernel
  if private_method_defined?(:load_data) && !private_method_defined?(:nx_anim_load_data)
    alias_method :nx_anim_load_data, :load_data
    def load_data(*a)
      f = a[0]
      return nx_anim_load_data(*a) unless a.size == 1 && f.is_a?(String) && f =~ NXAnimCache::PATH
      key = f.downcase.sub(%r{\A\./}, "")
      return NXAnimCache.data if NXAnimCache.path == key
      r = nx_anim_load_data(*a)
      NXAnimCache.data = r
      NXAnimCache.path = key
      NXCompat.log("#{f}: kept for the next animations")
      r
    end
    private :load_data
  end
  if private_method_defined?(:save_data) && !private_method_defined?(:nx_anim_save_data)
    alias_method :nx_anim_save_data, :save_data
    def save_data(obj, f, *a)
      NXAnimCache.path = NXAnimCache.data = nil if f.is_a?(String) && f =~ NXAnimCache::PATH
      nx_anim_save_data(obj, f, *a)
    end
    private :save_data
  end
end

# GC.start without arguments: a full collection that stops the game until it
# ends. Older Essentials calls it on every map transfer (Scene_Map
# transfer_player) and battle start, and from its image caches' clear: about
# 30 ms on a PC for a big game's heap, so 100-190 ms on the Switch. Here it
# starts the same full collection incrementally, so Ruby spreads the marking
# and sweeping over the next frames (0.3 ms on the PC). Calls with options
# keep them. Idea from the mkxp-z-nx Switch port (cache_gc.rb), applied to
# every GC.start since most games call it themselves.
module GC
  class << self
    unless method_defined?(:nx_full_start)
      alias_method :nx_full_start, :start
      def start(*a, **k)
        return nx_full_start(*a, **k) unless a.empty? && k.empty?
        nx_full_start(full_mark: true, immediate_mark: false, immediate_sweep: false)
      end
    end
  end
end

# One "Loading" frame before the game's scripts run. mkxp-z shows a frame only
# on Graphics.update, so the screen stayed black while a big game compiled its
# scripts and loaded its data (Empyrean: ~11 s). It stays until the game draws
# its own. Idea from the mkxp-z-nx Switch port (loading_screen.rb).
module NXLoading
  def self.show
    w, h = Graphics.width, Graphics.height
    b = Bitmap.new(w, h)
    b.fill_rect(b.rect, Color.new(14, 16, 24))
    title = (System.game_title.to_s rescue "").strip
    title = "" if title.size > 60
    size = [h / 16, 16].max
    b.font.bold = true
    b.font.size = size
    b.font.color = Color.new(235, 238, 245)
    b.draw_text(0, h / 2 - size * 2, w, size * 2, title, 1) unless title.empty?
    b.font.bold = false
    b.font.size = [size * 3 / 4, 14].max
    b.font.color = Color.new(150, 156, 175)
    b.draw_text(0, h / 2, w, size * 2, "Loading...", 1)
    s = Sprite.new
    s.bitmap = b
    s.z = 0x7fffffff
    Graphics.update
    s.dispose
    b.dispose
  rescue StandardError => e
    NXCompat.log("loading screen: #{e.class}: #{e.message}")
  end
end
NXLoading.show

NXCompat.log("loaded")
