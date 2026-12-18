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
-- Latence du rendu : 3 cycles pixel -> hdmi_generator avec PIXEL_LATENCY = 3.
-- v2 : bornes des rectangles précalculées au COMMIT, priorité en 2 étages
--      (groupes de 16 sprites) pour tenir 74,25 MHz avec 64 sprites.

library ieee;
use ieee.std_logic_1164.all;
use ieee.numeric_std.all;

entity sprites_avalon is
    generic (
        N_SPRITES : positive := 64          -- de 1 à 64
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

    -- Registres affichés (domaine pixel) : bornes précalculées au COMMIT
    type coord_array is array (0 to N_SPRITES - 1) of unsigned(16 downto 0);
    type rgb_array   is array (0 to N_SPRITES - 1) of std_logic_vector(23 downto 0);
    signal a_x0, a_x1, a_y0, a_y1 : coord_array;     -- [x0, x1[ et [y0, y1[
    signal a_rgb                  : rgb_array;
    signal a_vis                  : std_logic_vector(N_SPRITES - 1 downto 0);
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
    constant GRP_SIZE    : positive := 16;
    constant N_GROUPS : positive := (N_SPRITES + GRP_SIZE - 1) / GRP_SIZE;
    type grp_rgb_t is array (0 to N_GROUPS - 1) of std_logic_vector(23 downto 0);
    signal hit                  : std_logic_vector(N_SPRITES - 1 downto 0);
    signal grp_hit              : std_logic_vector(N_GROUPS - 1 downto 0);
    signal grp_rgb              : grp_rgb_t;
    signal active_d1, active_d2 : std_logic;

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
            a_x0      <= (others => (others => '0'));
            a_x1      <= (others => (others => '0'));
            a_y0      <= (others => (others => '0'));
            a_y1      <= (others => (others => '0'));
            a_rgb     <= (others => (others => '0'));
            a_vis     <= (others => '0');
            a_bg      <= (others => '0');
        elsif rising_edge(pix_clk) then
            commit_s1 <= commit_tgl;
            commit_s2 <= commit_s1;

            if pix_new_frame = '1' then
                frame_tgl <= not frame_tgl;          -- prévient le domaine 50 MHz
                if commit_s2 /= done_tgl then        -- un COMMIT est en attente
                    for k in 0 to N_SPRITES - 1 loop
                        a_x0(k)  <= resize(unsigned(s_pos(k)(15 downto 0)), 17);
                        a_x1(k)  <= resize(unsigned(s_pos(k)(15 downto 0)), 17)
                                  + resize(unsigned(s_size(k)(15 downto 0)), 17);
                        a_y0(k)  <= resize(unsigned(s_pos(k)(31 downto 16)), 17);
                        a_y1(k)  <= resize(unsigned(s_pos(k)(31 downto 16)), 17)
                                  + resize(unsigned(s_size(k)(31 downto 16)), 17);
                        a_rgb(k) <= s_color(k)(23 downto 0);
                        a_vis(k) <= s_color(k)(31);
                    end loop;
                    a_bg     <= s_bg;
                    done_tgl <= commit_s2;
                end if;
            end if;
        end if;
    end process;

    ------------------------------------------------------------------
    -- Domaine pixel : rendu en 3 étages
    ------------------------------------------------------------------
    process (pix_clk)
        variable x, y : unsigned(16 downto 0);
        variable c    : std_logic_vector(23 downto 0);
        variable f    : std_logic;
        variable k    : natural range 0 to N_GROUPS * GRP_SIZE;
    begin
        if rising_edge(pix_clk) then
            -- Étage 1 : le pixel (x, y) est-il dans le sprite k ? (4 comparaisons, sans addition)
            x := resize(unsigned(pix_x), 17);
            y := resize(unsigned(pix_y), 17);
            for i in 0 to N_SPRITES - 1 loop
                if a_vis(i) = '1' and x >= a_x0(i) and x < a_x1(i)
                                  and y >= a_y0(i) and y < a_y1(i) then
                    hit(i) <= '1';
                else
                    hit(i) <= '0';
                end if;
            end loop;
            active_d1 <= pix_active;

            -- Étage 2 : priorité dans chaque groupe de 16 (le plus grand numéro gagne)
            for g in 0 to N_GROUPS - 1 loop
                f := '0';
                c := (others => '0');
                for i in 0 to GRP_SIZE - 1 loop
                    k := g * GRP_SIZE + i;
                    if k < N_SPRITES then
                        if hit(k) = '1' then
                            f := '1';
                            c := a_rgb(k);
                        end if;
                    end if;
                end loop;
                grp_hit(g) <= f;
                grp_rgb(g) <= c;
            end loop;
            active_d2 <= active_d1;

            -- Étage 3 : priorité entre les groupes, sinon couleur du fond
            c := a_bg;
            for g in 0 to N_GROUPS - 1 loop
                if grp_hit(g) = '1' then
                    c := grp_rgb(g);
                end if;
            end loop;
            if active_d2 = '1' then
                pix_rgb <= c;
            else
                pix_rgb <= (others => '0');
            end if;
        end if;
    end process;

end architecture;
