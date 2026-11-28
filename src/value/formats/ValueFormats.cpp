/*
 * VGMTrans (c) 2002-2026
 * Licensed under the zlib license,
 * refer to the included LICENSE.txt file
 */

#include "value/formats/ValueFormats.h"

#include "value/extractors/CueExtractor.h"
#include "value/extractors/MameRomSetExtractor.h"
#include "value/extractors/PsfExtractor.h"
#include "value/extractors/SnesRsnExtractor.h"
#include "value/extractors/SnesSpcExtractor.h"
#include "value/formats/Akao/Akao.h"
#include "value/formats/AkaoSnes/AkaoSnes.h"
#include "value/formats/AsciiShuichiSnes/AsciiShuichiSnes.h"
#include "value/formats/CapcomSnes/CapcomSnes.h"
#include "value/formats/ChunSnes/ChunSnes.h"
#include "value/formats/CompileSnes/CompileSnes.h"
#include "value/formats/CPS/Cps.h"
#include "value/formats/FalcomSnes/FalcomSnes.h"
#include "value/formats/GraphResSnes/GraphResSnes.h"
#include "value/formats/HeartBeatPS1/HeartBeatPS1.h"
#include "value/formats/HeartBeatSnes/HeartBeatSnes.h"
#include "value/formats/HudsonSnes/HudsonSnes.h"
#include "value/formats/ItikitiSnes/ItikitiSnes.h"
#include "value/formats/KonamiArcade/KonamiArcade.h"
#include "value/formats/KonamiPS1/KonamiPS1.h"
#include "value/formats/KonamiTMNT2/KonamiTMNT2.h"
#include "value/formats/KonamiSnes/KonamiSnes.h"
#include "value/formats/MP2k/MP2k.h"
#include "value/formats/MoriSnes/MoriSnes.h"
#include "value/formats/NamcoSnes/NamcoSnes.h"
#include "value/formats/NeverlandSnes/NeverlandSnes.h"
#include "value/formats/NinSnes/NinSnes.h"
#include "value/formats/HOSA/HOSA.h"
#include "value/formats/OceanSnes/OceanSnes.h"
#include "value/formats/PandoraBoxSnes/PandoraBoxSnes.h"
#include "value/formats/PrismSnes/PrismSnes.h"
#include "value/formats/RareSnes/RareSnes.h"
#include "value/formats/NDS/Nds.h"
#include "value/formats/SculptSoftSnes/SculptSoftSnes.h"
#include "value/formats/SegSat/SegSat.h"
#include "value/formats/SonyPS1/SonyPS1.h"
#include "value/formats/SonyPS2/SonyPS2.h"
#include "value/formats/SoftCreatSnes/SoftCreatSnes.h"
#include "value/formats/SquarePS2/SquarePS2.h"
#include "value/formats/SuzukiPS1/SuzukiPS1.h"
#include "value/formats/SuzukiSnes/SuzukiSnes.h"
#include "value/formats/TamsoftPS1/TamsoftPS1.h"
#include "value/formats/TriAcePS1/TriAcePS1.h"
#include "value/formats/WinkysoftSnes/WinkysoftSnes.h"
#include "value/formats/WolfTeamSnes/WolfTeamSnes.h"
#include "value/session/Session.h"

#include <array>
#include <exception>
#include <filesystem>

namespace vgmtrans::formats {

namespace {

[[nodiscard]] std::optional<std::filesystem::path> defaultMameRomDatabasePath() {
  std::error_code currentPathError;
  const auto currentPath = std::filesystem::current_path(currentPathError);
  std::array<std::filesystem::path, 5> candidates{
      currentPathError ? std::filesystem::path{} : currentPath / "mame_roms.json",
      currentPathError ? std::filesystem::path{} : currentPath / "bin" / "mame_roms.json",
      currentPathError ? std::filesystem::path{}
                       : (currentPath / ".." / "Resources" / "mame_roms.json").lexically_normal(),
#if defined(VGMTRANS_DATA_DIR)
      std::filesystem::path(VGMTRANS_DATA_DIR) / "mame_roms.json",
#else
      std::filesystem::path{},
#endif
#if defined(DEV_ENV_BUILD_TREE)
      std::filesystem::path(DEV_ENV_BUILD_TREE) / "mame_roms.json",
#else
      std::filesystem::path{},
#endif
  };

  for (const auto& candidate : candidates) {
    std::error_code error;
    if (!candidate.empty() && std::filesystem::is_regular_file(candidate, error) && !error) {
      return candidate;
    }
  }
  return std::nullopt;
}

}  // namespace

void registerValueFormats(core::Session& session,
                          const std::optional<std::filesystem::path>& mameRomDatabase) {
  session.registerExtractor(cue::cueExtractor());
  const auto mameDatabasePath = mameRomDatabase ? mameRomDatabase : defaultMameRomDatabasePath();
  if (mameDatabasePath) {
    try {
      session.registerExtractor(mame::mameRomSetExtractor(mame::RomDatabase::load(*mameDatabasePath)));
    } catch (const std::exception&) {
      if (mameRomDatabase) {
        throw;
      }
    }
  }
  session.registerExtractor(snes_rsn::snesRsnExtractor());
  session.registerExtractor(snes_spc::snesSpcExtractor());
  session.registerExtractor(psf::psfExtractor());
  session.registerExtractor(triace_ps1::triAcePs1Extractor());
  session.registerFormat(ascii_shuichi_snes::module());
  session.registerFormat(capcom_snes::capcomSnesModule());
  session.registerFormat(chun_snes::module());
  session.registerFormat(compile_snes::module());
  session.registerFormat(cps::cpsModule());
  session.registerFormat(falcom_snes::module());
  session.registerFormat(graph_res_snes::module());
  session.registerFormat(heartbeat_ps1::heartBeatPs1Module());
  session.registerFormat(heartbeat_snes::module());
  session.registerFormat(hudson_snes::module());
  session.registerFormat(itikiti_snes::module());
  session.registerFormat(nds::ndsModule());
  session.registerFormat(akao_snes::akaoSnesModule());
  session.registerFormat(akao::akaoModule());
  session.registerFormat(konami_arcade::konamiArcadeModule());
  session.registerFormat(konami_ps1::konamiPs1Module());
  session.registerFormat(konami_tmnt2::module());
  session.registerFormat(konami_snes::konamiSnesModule());
  session.registerFormat(mp2k::mp2kModule());
  session.registerFormat(mori_snes::module());
  session.registerFormat(namco_snes::module());
  session.registerFormat(neverland_snes::module());
  session.registerFormat(nin_snes::module());
  session.registerFormat(hosa::module());
  session.registerFormat(ocean_snes::module());
  session.registerFormat(pandora_box_snes::module());
  session.registerFormat(prism_snes::module());
  session.registerFormat(rare_snes::module());
  session.registerFormat(sculpt_soft_snes::module());
  session.registerFormat(segsat::segSatModule());
  session.registerFormat(sony_ps1::sonyPs1Module());
  session.registerFormat(sony_ps2::module());
  session.registerFormat(softcreat_snes::module());
  session.registerFormat(square_ps2::module());
  session.registerFormat(suzuki_ps1::suzukiPs1Module());
  session.registerFormat(suzuki_snes::module());
  session.registerFormat(tamsoft_ps1::module());
  session.registerFormat(triace_ps1::triAcePs1Module());
  session.registerFormat(winkysoft_snes::module());
  session.registerFormat(wolf_team_snes::module());
}

}  // namespace vgmtrans::formats
