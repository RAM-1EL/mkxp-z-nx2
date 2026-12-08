# mkxp-z NX2: the key menu. The menu button (config.ini, [nx2] menu = MINUS)
# opens a grid of keyboard keys over the game; A sends the chosen key to the
# game (as a real key press: Input.trigger?, triggerex? and the game's own
# key reads all see it) or assigns it to a button for this game (saved in
# config.ini's [keys.<game>]); B or the menu button closes it. Its last row
# shows or hides the FPS counter (NXFps, top left of the screen).
#
# Loaded before the game's scripts: the Input methods and constants are
# taken now, so the menu still works when a game rewrites Input.
module NXKeys
  KEYS = [
    %w[F1 F2 F3 F4 F5 F6 F7 F8 F9 F10 F11 F12],
    ["Escape", "Return", "Space", "Tab", "Backspace", "Delete",
     "Left Shift", "Left Ctrl", "Left Alt", "Insert", "Home", "End"],
    %w[A B C D E F G H I J K L],
    %w[M N O P Q R S T U V W X],
    %w[Y Z 0 1 2 3 4 5 6 7 8 9],
    ["NX_FPS"], # not a key: the FPS counter, on or off
    ["NX_COVER"], # not a key: this screen as the game's cover (NXCover)
    ["NX_QUIT"], # not a key: back to the game list (asks first)
  ]
  LABELS = { "Escape" => "Esc", "Return" => "Entrée", "Space" => "Espace",
             "Backspace" => "Retour", "Delete" => "Suppr", "Left Shift" => "Maj",
             "Left Ctrl" => "Ctrl", "Left Alt" => "Alt", "Insert" => "Inser",
             "Home" => "Début", "End" => "Fin" }

  IN_UPDATE = Input.method(:update)
  IN_TRIGGER = Input.method(:trigger?)
  IN_REPEAT = Input.method(:repeat?)
  K_UP, K_DOWN, K_LEFT, K_RIGHT = Input::UP, Input::DOWN, Input::LEFT, Input::RIGHT
  K_OK, K_BACK = Input::C, Input::B
  REAL_W = Graphics.method(:width)
  REAL_H = Graphics.method(:height)

  @row = 0
  @col = 0
  @open = false

  def self.open?
    @open
  end

  ACTIONS = ["Envoyer au jeu", "Assigner à un bouton", "Annuler"]

  def self.run(update)
    @open = true
    @mode = :grid
    @act = 0
    @msg = nil
    w = REAL_W.call
    h = REAL_H.call
    vp = Viewport.new(0, 0, w, h)
    vp.z = 0x7fffffff
    sp = Sprite.new(vp)
    @sprite = sp
    @viewport = vp
    sp.bitmap = Bitmap.new(w, h)
    draw(sp.bitmap)
    sent = nil
    cover = false
    quit = false
    loop do
      update.call
      IN_UPDATE.call
      break if NX2.menu_requested?
      key = KEYS[@row][@col]
      redraw = true
      case @mode
      when :grid
        if IN_TRIGGER.call(K_BACK) then break
        elsif IN_TRIGGER.call(K_OK) && key == "NX_FPS"
          NXFps.on = !NXFps.on
          @msg = NXFps.on ? "Compteur FPS affiché (en haut à gauche)" : "Compteur FPS masqué"
        elsif IN_TRIGGER.call(K_OK) && key == "NX_QUIT"
          @mode = :quit
        elsif IN_TRIGGER.call(K_OK) && key == "NX_COVER"
          cover = true
          break
        elsif IN_TRIGGER.call(K_OK) then @mode = :action; @act = 0
        elsif IN_REPEAT.call(K_UP) then @row = (@row - 1) % KEYS.size; fit_col
        elsif IN_REPEAT.call(K_DOWN) then @row = (@row + 1) % KEYS.size; fit_col
        elsif IN_REPEAT.call(K_LEFT) then @col = (@col - 1) % KEYS[@row].size
        elsif IN_REPEAT.call(K_RIGHT) then @col = (@col + 1) % KEYS[@row].size
        else redraw = false
        end
      when :action
        if IN_TRIGGER.call(K_BACK) then @mode = :grid
        elsif IN_REPEAT.call(K_UP) then @act = (@act - 1) % ACTIONS.size
        elsif IN_REPEAT.call(K_DOWN) then @act = (@act + 1) % ACTIONS.size
        elsif IN_TRIGGER.call(K_OK)
          case @act
          when 0 then sent = key; break
          when 1 then @mode = :capture; NX2.capture_start
          else @mode = :grid
          end
        else redraw = false
        end
      when :quit
        if IN_TRIGGER.call(K_BACK) then @mode = :grid
        elsif IN_TRIGGER.call(K_OK)
          if NX2.back_to_menu
            NXCompat.log("key menu: back to the game list") if defined?(NXCompat)
            quit = true
            break
          end
          @msg = "Impossible de revenir au menu (lancé sans hbmenu ?)"
          @mode = :grid
        else
          redraw = false
        end
      when :capture
        if (button = NX2.capture_take)
          old = NX2.bindings.find { |b, _| b.casecmp(button) == 0 }
          if old && old[1].casecmp(key) == 0
            NX2.bind(button, nil)
            @msg = "#{bname(button)} : touche #{label(key)} retirée"
          elsif NX2.bind(button, key)
            @msg = "#{bname(button)} = #{label(key)} (enregistré pour ce jeu)"
          elsif NX2.bindings.any? { |b, k| b.casecmp(button) == 0 && k.casecmp(key) == 0 }
            @msg = "#{bname(button)} = #{label(key)} (pas enregistré : config.ini illisible)"
          else
            @msg = "Impossible d'assigner #{bname(button)}"
          end
          NXCompat.log("key menu: #{button} = #{key}") if defined?(NXCompat)
          @mode = :grid
        elsif IN_TRIGGER.call(K_BACK)
          NX2.capture_stop
          @mode = :grid
        else
          redraw = false
        end
      end
      draw(sp.bitmap) if redraw
    end
    close_overlay
    # One more frame without the overlay, then the key: the game reads it
    # on its next Input.update.
    update.call
    NXCover.take(true) if cover
    loop { update.call } if quit # the engine ends the game (SDL_QUIT)
    if sent
      NX2.press_key(sent)
      NXCompat.log("key menu: #{sent}") if defined?(NXCompat)
    end
  rescue StandardError => e
    # The menu's own failures stay here; SystemExit and mkxp-z's Reset
    # (raised by Graphics.update) go on to the game, as without the menu.
    NXCompat.log("key menu failed: #{e.class}: #{e.message}") if defined?(NXCompat)
  ensure
    close_overlay
    NX2.capture_stop
    @open = false
  end

  # Rows have different lengths (the FPS row has one entry)
  def self.fit_col
    @col = [@col, KEYS[@row].size - 1].min
  end

  def self.close_overlay
    if @sprite && !@sprite.disposed?
      @sprite.bitmap.dispose if @sprite.bitmap && !@sprite.bitmap.disposed?
      @sprite.dispose
    end
    @viewport.dispose if @viewport && !@viewport.disposed?
    @sprite = @viewport = nil
  end

  BNAMES = { "PLUS" => "+", "MINUS" => "-", "LSTICK" => "Stick G", "RSTICK" => "Stick D",
             "UP" => "Haut", "DOWN" => "Bas", "LEFT" => "Gauche", "RIGHT" => "Droite" }

  def self.bname(b)
    BNAMES[b.upcase] || b.upcase
  end

  def self.label(k)
    return (NXFps.on ? "Compteur FPS : affiché" : "Compteur FPS : masqué") if k == "NX_FPS"
    return "Image du jeu dans le menu de départ : cet écran" if k == "NX_COVER"
    return "Retour au menu des jeux" if k == "NX_QUIT"
    LABELS[k] || k
  end

  def self.font(b, size, bold, color)
    b.font.size = [size.round, 8].max
    b.font.bold = bold
    b.font.color = color
  end

  def self.draw(b)
    w = b.width
    h = b.height
    b.clear
    b.fill_rect(0, 0, w, h, Color.new(8, 10, 18, 210))
    cols = 12
    pad = (w / 40.0).round
    gap = [(w / 160.0).round, 1].max
    cw = (w - pad * 2 - gap * (cols - 1)) / cols
    ch = [(h / 11.0).round, cw].min
    top = (h - (KEYS.size + 4) * (ch + gap)) / 2 + ch
    tw = w - pad * 2
    font(b, ch * 0.5, true, Color.new(235, 238, 245))
    b.draw_text(pad, top - ch - gap, tw, ch, "Touches du clavier", 1)
    KEYS.each_with_index do |row, r|
      row.each_with_index do |key, c|
        x = pad + c * (cw + gap)
        if row.size == 1
          # A whole-width entry (FPS counter)
          sel = r == @row
          b.fill_rect(pad, top + r * (ch + gap), tw, ch, sel ? Color.new(90, 150, 255) : Color.new(40, 46, 64))
          font(b, ch * 0.42, true, sel ? Color.new(255, 255, 255) : Color.new(200, 206, 220))
          b.draw_text(pad, top + r * (ch + gap), tw, ch, label(key), 1)
          next
        end
        y = top + r * (ch + gap)
        sel = r == @row && c == @col
        b.fill_rect(x, y, cw, ch, sel ? Color.new(90, 150, 255) : Color.new(40, 46, 64))
        l = label(key)
        font(b, ch * (l.size > 4 ? 0.3 : 0.42), true, sel ? Color.new(255, 255, 255) : Color.new(200, 206, 220))
        b.draw_text(x, y, cw, ch, l, 1)
      end
    end
    y = top + KEYS.size * (ch + gap) + gap
    font(b, ch * 0.36, false, Color.new(170, 178, 196))
    b.draw_text(pad, y, tw, ch, "A : choisir      B : fermer", 1)
    binds = NX2.bindings.map { |bt, k| "#{bname(bt)} = #{label(k)}" }
    font(b, ch * 0.36, false, Color.new(150, 200, 255))
    b.draw_text(pad, y + ch, tw, ch, binds.empty? ? "Aucun bouton assigné pour ce jeu" : "Ce jeu : " + binds.join("   "), 1)
    if @msg
      font(b, ch * 0.36, true, Color.new(140, 230, 160))
      b.draw_text(pad, y + ch * 2, tw, ch, @msg, 1)
    end
    key = KEYS[@row][@col]
    case @mode
    when :action
      bw = [w / 2, cw * 7].max
      bh = ch * (ACTIONS.size + 1) + gap * ACTIONS.size
      bx = (w - bw) / 2
      by = (h - bh) / 2
      b.fill_rect(bx - 2, by - 2, bw + 4, bh + 4, Color.new(90, 150, 255))
      b.fill_rect(bx, by, bw, bh, Color.new(20, 24, 36))
      font(b, ch * 0.42, true, Color.new(235, 238, 245))
      b.draw_text(bx, by, bw, ch, "Touche #{label(key)}", 1)
      ACTIONS.each_with_index do |t, i|
        yy = by + (i + 1) * (ch + gap)
        sel = i == @act
        b.fill_rect(bx + gap * 2, yy, bw - gap * 4, ch, Color.new(90, 150, 255)) if sel
        font(b, ch * 0.4, sel, sel ? Color.new(255, 255, 255) : Color.new(200, 206, 220))
        b.draw_text(bx, yy, bw, ch, t, 1)
      end
    when :quit
      bw = [w * 3 / 4, cw * 9].max
      bh = ch * 3
      bx = (w - bw) / 2
      by = (h - bh) / 2
      b.fill_rect(bx - 2, by - 2, bw + 4, bh + 4, Color.new(230, 120, 90))
      b.fill_rect(bx, by, bw, bh, Color.new(20, 24, 36))
      font(b, ch * 0.42, true, Color.new(235, 238, 245))
      b.draw_text(bx, by, bw, ch, "Revenir au menu des jeux ?", 1)
      font(b, ch * 0.34, false, Color.new(255, 200, 180))
      b.draw_text(bx, by + ch, bw, ch, "Ce qui n'est pas sauvegardé sera perdu", 1)
      font(b, ch * 0.34, false, Color.new(200, 206, 220))
      b.draw_text(bx, by + ch * 2, bw, ch, "A : revenir au menu      B : annuler", 1)
    when :capture
      bw = [w * 3 / 4, cw * 9].max
      bh = ch * 3
      bx = (w - bw) / 2
      by = (h - bh) / 2
      b.fill_rect(bx - 2, by - 2, bw + 4, bh + 4, Color.new(90, 150, 255))
      b.fill_rect(bx, by, bw, bh, Color.new(20, 24, 36))
      font(b, ch * 0.42, true, Color.new(235, 238, 245))
      b.draw_text(bx, by, bw, ch, "Appuie sur le bouton qui enverra #{label(key)}", 1)
      font(b, ch * 0.34, false, Color.new(200, 206, 220))
      b.draw_text(bx, by + ch, bw, ch, "L, R, ZL, ZR, X, Y, +, sticks", 1)
      b.draw_text(bx, by + ch * 2, bw, ch, "B : annuler   (même bouton + même touche = retirer)", 1)
    end
  end
end

# The game's cover in the game selection screen (switch/native/nx_picker.h):
# a capture of the screen, sdmc:/mkxp/system/nx2/covers/<game>.png. Taken
# by itself at the first A press after 3 s of play that falls on a bright,
# detailed screen (the title screen's "press A", most of the time), when the
# game has no cover yet; or from the key menu, which also drops an image
# chosen in the selection screen with Y (<game>.pick).
module NXCover
  DIR = "sdmc:/mkxp/system/nx2/covers"
  SNAP = (::Graphics.method(:snap_to_bitmap) rescue nil)
  @auto = nil
  @since = nil

  class << self
    def path(ext = "png")
      "#{DIR}/#{NX2.game}.#{ext}"
    end

    def auto_tick
      return if @auto == :done
      if @auto.nil?
        @auto = File.exist?(path) || File.exist?(path("pick")) ? :done : :wait
        @since = Process.clock_gettime(Process::CLOCK_MONOTONIC)
        return
      end
      return if Process.clock_gettime(Process::CLOCK_MONOTONIC) - @since < 3
      return unless NXKeys::IN_TRIGGER.call(NXKeys::K_OK)
      @auto = :done if take(false)
    rescue StandardError => e
      NXCompat.log("cover failed: #{e.class}: #{e.message}") if defined?(NXCompat)
      @auto = :done
    end

    # The screen now, without the FPS counter; false if it is too dark or
    # plain for an automatic cover
    def take(manual)
      return false unless SNAP
      fps = NXFps.on
      NXFps.on = false if fps
      bmp = SNAP.call
      NXFps.on = true if fps
      begin
        ok = manual || bright?(bmp)
        if ok
          Dir.mkdir(DIR) rescue nil
          write_png(bmp, path)
          File.delete(path("pick")) if manual && File.exist?(path("pick"))
          @auto = :done
        end
        NXCompat.log("cover #{manual ? 'taken' : ok ? 'captured' : 'skipped (dark screen)'}: #{path}") if defined?(NXCompat)
        ok
      ensure
        bmp.dispose
      end
    end

    def bright?(bmp)
      raw = bmp.raw_data
      w = bmp.width
      h = bmp.height
      sum = sq = 0.0
      n = 0
      12.times do |sy|
        16.times do |sx|
          o = (((2 * sy + 1) * h / 24) * w + (2 * sx + 1) * w / 32) * 4
          l = 0.3 * raw.getbyte(o) + 0.59 * raw.getbyte(o + 1) + 0.11 * raw.getbyte(o + 2)
          sum += l
          sq += l * l
          n += 1
        end
      end
      mean = sum / n
      dev = Math.sqrt([sq / n - mean * mean, 0].max)
      mean >= 35 && dev >= 18
    end

    def write_png(bmp, filename)
      raw = bmp.raw_data
      w4 = bmp.width * 4
      z = Zlib::Deflate.new(6)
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
  end
end

# The FPS counter: frames the game shows per second (Graphics.update calls),
# in the top left corner, redrawn once a second. Shown or hidden from the
# key menu; off at each launch.
module NXFps
  @on = false
  @frames = 0
  @since = nil
  @fps = nil

  class << self
    attr_reader :on

    def on=(v)
      @on = v
      v ? (@frames = 0; @since = now; @fps = nil) : dispose
    end

    def now
      Process.clock_gettime(Process::CLOCK_MONOTONIC)
    end

    def tick
      return unless @on
      @frames += 1
      t = now
      if t - @since >= 1.0
        @fps = (@frames / (t - @since)).round
        @frames = 0
        @since = t
        draw
      elsif !@sprite || @sprite.disposed?
        draw
      end
    rescue StandardError => e
      NXCompat.log("fps counter failed: #{e.class}: #{e.message}") if defined?(NXCompat)
      @on = false
    end

    def draw
      h = NXKeys::REAL_H.call
      size = [[h / 22, 12].max, 40].min
      if !@sprite || @sprite.disposed? || @size != size
        dispose
        @size = size
        @sprite = Sprite.new
        @sprite.z = 0x7ffffffe # under the key menu, above the game
        @sprite.x = @sprite.y = 2
        @sprite.bitmap = Bitmap.new(size * 4, size + size / 3)
      end
      b = @sprite.bitmap
      b.clear
      b.fill_rect(0, 0, b.width, b.height, Color.new(0, 0, 0, 150))
      b.font.size = size
      b.font.bold = true
      b.font.color = !@fps ? Color.new(220, 220, 220) : @fps >= 38 ? Color.new(120, 235, 140) : @fps >= 25 ? Color.new(250, 210, 90) : Color.new(255, 110, 100)
      b.draw_text(0, 0, b.width, b.height, @fps ? "#{@fps} FPS" : "-- FPS", 1)
    end

    def dispose
      if @sprite && !@sprite.disposed?
        @sprite.bitmap.dispose if @sprite.bitmap && !@sprite.bitmap.disposed?
        @sprite.dispose
      end
      @sprite = nil
    end
  end
end

class << Graphics
  alias_method :nx_keys_update, :update
  def update(*args)
    nx_keys_update(*args)
    unless defined?(NXThreads) && NXThreads.current
      NXFps.tick
      NXCover.auto_tick
    end
    # Opened from the game's main code only (not from a thread nx_compat.rb
    # runs as a fiber)
    if !NXKeys.open? && !(defined?(NXThreads) && NXThreads.current) && NX2.menu_requested?
      NXKeys.run(method(:nx_keys_update))
    end
  end
end
