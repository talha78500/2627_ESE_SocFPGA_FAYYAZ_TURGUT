-- sprites_avalon.vhd : IP Sprites (TP4 étape 3)
--
-- Jusqu'à 64 rectangles de couleur unie, écrits par le HPS (Avalon-MM, 50 MHz)
-- et dessinés à la volée dans le domaine pixel (74,25 MHz).
--
-- Carte des registres (adresses en octets, base = adresse de l'IP) :
--   0x000 + 16*k : SPRITE[k].POS    bits 15-0 = x,       bits 31-16 = y
--   0x004 + 16*k : SPRITE[k].SIZE   bits 15-0 = largeur, bits 31-16 = hauteur
--   0x008 + 16*k : SPRITE[k].COLOR  bits 23-0 = RGB,     bit 31 = visible
--   0x00C + 16*k : réservé
--   0x400 : CTRL      écriture bit 0 = 1 -> COMMIT (copie au prochain blanking)
--                     lecture  bit 0 = COMMIT en attente
--   0x404 : IRQ       lecture  bit 0 = IRQ de frame en attente, bit 1 = IRQ activée
--                     écriture bit 0 = 1 -> acquitte, bit 1 = activer l'IRQ
--   0x408 : FRAME     compteur d'images (lecture seule)
--   0x40C : BG_COLOR  bits 23-0 = couleur du fond (appliquée au COMMIT)
--
-- Double tampon : le HPS écrit les registres "brouillon" (s_*) puis COMMIT.
-- La copie vers les registres "affichés" (a_*) se fait au début du blanking
-- vertical (pix_new_frame) : jamais d'image à moitié mise à jour.
-- Règle logicielle : ne pas modifier les sprites entre un COMMIT et la frame
-- suivante (le jeu écrit juste après l'interruption de frame, puis COMMIT).
--
-- Latence du rendu : 2 cycles pixel -> hdmi_generator avec PIXEL_LATENCY = 2.

library ieee;
use ieee.std_logic_1164.all;
use ieee.numeric_std.all;

entity sprites_avalon is
    generic (
        N_SPRITES : positive := 16          -- de 1 à 64
    );
    port (
        -- Domaine Avalon (50 MHz)
        clk           : in  std_logic;
        reset_n       : in  std_logic;
        avs_address   : in  std_logic_vector(8 downto 0);   -- adresse en mots de 32 bits
        avs_read      : in  std_logic;
        avs_write     : in  std_logic;
        avs_writedata : in  std_logic_vector(31 downto 0);
        avs_readdata  : out std_logic_vector(31 downto 0);
        irq           : out std_logic;

        -- Domaine pixel (conduit vers hdmi_top)
        pix_clk       : in  std_logic;
        pix_x         : in  std_logic_vector(10 downto 0);  -- 0 à 1279
        pix_y         : in  std_logic_vector(9 downto 0);   -- 0 à 719
        pix_active    : in  std_logic;
        pix_new_frame : in  std_logic;
        pix_rgb       : out std_logic_vector(23 downto 0)
    );
end entity;

architecture rtl of sprites_avalon is

    type word_array is array (0 to N_SPRITES - 1) of std_logic_vector(31 downto 0);

    -- Registres brouillon (domaine 50 MHz, écrits par le HPS)
    signal s_pos, s_size, s_color : word_array;
    signal s_bg                   : std_logic_vector(23 downto 0);

    -- Registres affichés (domaine pixel, lus par le rendu)
    signal a_pos, a_size, a_color : word_array;
    signal a_bg                   : std_logic_vector(23 downto 0);

    -- COMMIT : bascule (toggle) 50 MHz -> pixel, accusé pixel -> 50 MHz
    signal commit_tgl           : std_logic;            -- 50 MHz
    signal commit_s1, commit_s2 : std_logic;            -- pixel (synchroniseur)
    signal done_tgl             : std_logic;            -- pixel
    signal done_s1, done_s2     : std_logic;            -- 50 MHz (synchroniseur)

    -- Nouvelle frame : bascule pixel -> 50 MHz
    signal frame_tgl                    : std_logic;    -- pixel
    signal frame_s1, frame_s2, frame_s3 : std_logic;    -- 50 MHz
    signal frame_cnt                    : unsigned(31 downto 0);
    signal irq_pending, irq_enable      : std_logic;

    -- Rendu
    signal hit       : std_logic_vector(N_SPRITES - 1 downto 0);
    signal active_d1 : std_logic;

begin

    ------------------------------------------------------------------
    -- Domaine Avalon : écritures, lectures, IRQ
    ------------------------------------------------------------------
    process (clk, reset_n)
        variable k : natural range 0 to 63;
    begin
        if reset_n = '0' then
            s_pos        <= (others => (others => '0'));
            s_size       <= (others => (others => '0'));
            s_color      <= (others => (others => '0'));
            s_bg         <= (others => '0');
            commit_tgl   <= '0';
            done_s1      <= '0';
            done_s2      <= '0';
            frame_s1     <= '0';
            frame_s2     <= '0';
            frame_s3     <= '0';
            frame_cnt    <= (others => '0');
            irq_pending  <= '0';
            irq_enable   <= '0';
            avs_readdata <= (others => '0');
        elsif rising_edge(clk) then
            -- Synchroniseurs (2 bascules) des bascules venant du domaine pixel
            done_s1  <= done_tgl;
            done_s2  <= done_s1;
            frame_s1 <= frame_tgl;
            frame_s2 <= frame_s1;
            frame_s3 <= frame_s2;

            -- Écritures
            if avs_write = '1' then
                if avs_address(8) = '0' then                 -- zone des sprites
                    k := to_integer(unsigned(avs_address(7 downto 2)));
                    if k < N_SPRITES then
                        case avs_address(1 downto 0) is
                            when "00"   => s_pos(k)   <= avs_writedata;
                            when "01"   => s_size(k)  <= avs_writedata;
                            when "10"   => s_color(k) <= avs_writedata;
                            when others => null;
                        end case;
                    end if;
                else                                          -- registres de contrôle
                    case avs_address(1 downto 0) is
                        when "00" =>                          -- CTRL
                            if avs_writedata(0) = '1' then
                                commit_tgl <= not commit_tgl;
                            end if;
                        when "01" =>                          -- IRQ
                            if avs_writedata(0) = '1' then
                                irq_pending <= '0';
                            end if;
                            irq_enable <= avs_writedata(1);
                        when "11" =>                          -- BG_COLOR
                            s_bg <= avs_writedata(23 downto 0);
                        when others => null;
                    end case;
                end if;
            end if;

            -- Nouvelle frame (après l'écriture : si les deux arrivent ensemble,
            -- la nouvelle frame l'emporte sur l'acquittement)
            if frame_s2 /= frame_s3 then
                frame_cnt   <= frame_cnt + 1;
                irq_pending <= '1';
            end if;

            -- Lectures (données disponibles au cycle suivant : Read wait = 1)
            if avs_read = '1' then
                if avs_address(8) = '0' then
                    k := to_integer(unsigned(avs_address(7 downto 2)));
                    avs_readdata <= (others => '0');
                    if k < N_SPRITES then
                        case avs_address(1 downto 0) is
                            when "00"   => avs_readdata <= s_pos(k);
                            when "01"   => avs_readdata <= s_size(k);
                            when "10"   => avs_readdata <= s_color(k);
                            when others => null;
                        end case;
                    end if;
                else
                    case avs_address(1 downto 0) is
                        when "00"   => avs_readdata <= (0 => commit_tgl xor done_s2, others => '0');
                        when "01"   => avs_readdata <= (0 => irq_pending, 1 => irq_enable, others => '0');
                        when "10"   => avs_readdata <= std_logic_vector(frame_cnt);
                        when others => avs_readdata <= x"00" & s_bg;
                    end case;
                end if;
            end if;
        end if;
    end process;

    irq <= irq_pending and irq_enable;

    ------------------------------------------------------------------
    -- Domaine pixel : copie au blanking (COMMIT) et signal de frame
    ------------------------------------------------------------------
    process (pix_clk, reset_n)
    begin
        if reset_n = '0' then
            commit_s1 <= '0';
            commit_s2 <= '0';
            done_tgl  <= '0';
            frame_tgl <= '0';
            a_pos     <= (others => (others => '0'));
            a_size    <= (others => (others => '0'));
            a_color   <= (others => (others => '0'));
            a_bg      <= (others => '0');
        elsif rising_edge(pix_clk) then
            commit_s1 <= commit_tgl;
            commit_s2 <= commit_s1;

            if pix_new_frame = '1' then
                frame_tgl <= not frame_tgl;          -- prévient le domaine 50 MHz
                if commit_s2 /= done_tgl then        -- un COMMIT est en attente
                    a_pos    <= s_pos;
                    a_size   <= s_size;
                    a_color  <= s_color;
                    a_bg     <= s_bg;
                    done_tgl <= commit_s2;
                end if;
            end if;
        end if;
    end process;

    ------------------------------------------------------------------
    -- Domaine pixel : rendu en 2 étages
    ------------------------------------------------------------------
    process (pix_clk)
        variable x, y, sx, sy, sw, sh : unsigned(16 downto 0);
        variable c                    : std_logic_vector(23 downto 0);
    begin
        if rising_edge(pix_clk) then
            -- Étage 1 : le pixel (x, y) est-il dans le sprite k ?
            x := resize(unsigned(pix_x), 17);
            y := resize(unsigned(pix_y), 17);
            for k in 0 to N_SPRITES - 1 loop
                sx := resize(unsigned(a_pos(k)(15 downto 0)), 17);
                sy := resize(unsigned(a_pos(k)(31 downto 16)), 17);
                sw := resize(unsigned(a_size(k)(15 downto 0)), 17);
                sh := resize(unsigned(a_size(k)(31 downto 16)), 17);
                if a_color(k)(31) = '1' and x >= sx and x < sx + sw
                                        and y >= sy and y < sy + sh then
                    hit(k) <= '1';
                else
                    hit(k) <= '0';
                end if;
            end loop;
            active_d1 <= pix_active;

            -- Étage 2 : priorité, le sprite de plus grand numéro passe devant
            c := a_bg;
            for k in 0 to N_SPRITES - 1 loop
                if hit(k) = '1' then
                    c := a_color(k)(23 downto 0);
                end if;
            end loop;
            if active_d1 = '1' then
                pix_rgb <= c;
            else
                pix_rgb <= (others => '0');
            end if;
        end if;
    end process;

end architecture;
