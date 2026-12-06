# mkxp-z NX2: the key menu. The menu button (config.ini, [nx2] menu = MINUS)
# opens a grid of keyboard keys over the game; A sends the chosen key to the
# game (as a real key press: Input.trigger?, triggerex? and the game's own
# key reads all see it), B or the menu button closes it.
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

  def self.run(update)
    @open = true
    w = REAL_W.call
    h = REAL_H.call
    vp = Viewport.new(0, 0, w, h)
    vp.z = 0x7fffffff
    sp = Sprite.new(vp)
    sp.bitmap = Bitmap.new(w, h)
    draw(sp.bitmap)
    sent = nil
    loop do
      update.call
      IN_UPDATE.call
      break if NX2.menu_requested? || IN_TRIGGER.call(K_BACK)
      if IN_TRIGGER.call(K_OK)
        sent = KEYS[@row][@col]
        break
      end
      moved = true
      if IN_REPEAT.call(K_UP) then @row = (@row - 1) % KEYS.size
      elsif IN_REPEAT.call(K_DOWN) then @row = (@row + 1) % KEYS.size
      elsif IN_REPEAT.call(K_LEFT) then @col = (@col - 1) % KEYS[@row].size
      elsif IN_REPEAT.call(K_RIGHT) then @col = (@col + 1) % KEYS[@row].size
      else moved = false
      end
      draw(sp.bitmap) if moved
    end
    sp.bitmap.dispose
    sp.dispose
    vp.dispose
    # One more frame without the overlay, then the key: the game reads it
    # on its next Input.update.
    update.call
    if sent
      NX2.press_key(sent)
      NXCompat.log("key menu: #{sent}") if defined?(NXCompat)
    end
  rescue Exception => e
    NXCompat.log("key menu failed: #{e.class}: #{e.message}") if defined?(NXCompat)
  ensure
    @open = false
  end

  def self.draw(b)
    w = b.width
    h = b.height
    b.clear
    b.fill_rect(0, 0, w, h, Color.new(8, 10, 18, 200))
    cols = 12
    pad = (w / 40.0).round
    gap = [(w / 160.0).round, 1].max
    cw = (w - pad * 2 - gap * (cols - 1)) / cols
    ch = [(h / 9.0).round, cw].min
    top = (h - KEYS.size * (ch + gap) - ch) / 2
    b.font.size = [(ch * 0.42).round, 8].max
    b.font.bold = true
    b.font.color = Color.new(235, 238, 245)
    b.draw_text(pad, top - ch, w - pad * 2, ch, "Touches du clavier", 1)
    KEYS.each_with_index do |row, r|
      row.each_with_index do |key, c|
        x = pad + c * (cw + gap)
        y = top + r * (ch + gap)
        sel = r == @row && c == @col
        b.fill_rect(x, y, cw, ch, sel ? Color.new(90, 150, 255) : Color.new(40, 46, 64))
        label = LABELS[key] || key
        b.font.size = [(ch * (label.size > 4 ? 0.3 : 0.42)).round, 8].max
        b.font.color = sel ? Color.new(255, 255, 255) : Color.new(200, 206, 220)
        b.draw_text(x, y, cw, ch, label, 1)
      end
    end
    b.font.size = [(ch * 0.36).round, 8].max
    b.font.bold = false
    b.font.color = Color.new(170, 178, 196)
    y = top + KEYS.size * (ch + gap) + gap
    b.draw_text(pad, y, w - pad * 2, ch, "A : envoyer      B : fermer", 1)
  end
end

class << Graphics
  alias_method :nx_keys_update, :update
  def update(*args)
    nx_keys_update(*args)
    if !NXKeys.open? && NX2.menu_requested?
      NXKeys.run(method(:nx_keys_update))
    end
  end
end
