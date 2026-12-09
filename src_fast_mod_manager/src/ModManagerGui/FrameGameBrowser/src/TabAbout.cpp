//
// Created by Adrien BLANCHET on 20/06/2020.
//

#include "TabAbout.h"
#include <Toolbox.h>

#include "Logger.h"

#include <borealis.hpp>



LoggerInit([]{
  Logger::setUserHeaderStr("[TabAbout]");
});

TabAbout::TabAbout() {
  LogWarning << "Building about tab..." << std::endl;

  // Subtitle
  auto* shortDescription = new brls::Label(
    brls::LabelStyle::REGULAR,
    "FastModManager is a high-speed fork of SimpleModManager for Nintendo Switch featuring instant zero-copy folder switching.",
    true
  );
  shortDescription->setHorizontalAlign(NVG_ALIGN_CENTER);
  this->addView(shortDescription);

  auto* table = new brls::BoxLayout(brls::BoxLayoutOrientation::HORIZONTAL);
  table->setSpacing(22);
  table->setHeight(260);

  auto* leftBox = new brls::BoxLayout(brls::BoxLayoutOrientation::VERTICAL);
  leftBox->setSpacing(22);
  leftBox->setWidth(500);
  leftBox->setParent(table);

  leftBox->addView(new brls::Header("Version " + Toolbox::getAppVersion() + " - FastModManager"));
  auto *changelog = new brls::Label(
    brls::LabelStyle::DESCRIPTION,
    " - Instant O(1) folder/file move via rename (< 5 ms, 0 bytes copied)\n"
    " - Zero duplicate storage & instant status detection via manifest\n"
    " - Safe multi-mod nesting & classic copy-mode fallback in Settings\n",
    true
  );
  changelog->setHorizontalAlign(NVG_ALIGN_LEFT);
  leftBox->addView(changelog);

  leftBox->addView(new brls::Header("Credits & License"));
  auto *copyright = new brls::Label(
    brls::LabelStyle::DESCRIPTION,
    "Based on SimpleModManager (GPL-v3.0)\n" \
        "\u00A9 2019 - 2026 Nadrino | Fast Move Edition by StratosNX",
    true
  );
  copyright->setHorizontalAlign(NVG_ALIGN_CENTER);
  leftBox->addView(copyright);

  auto* rightBox = new brls::BoxLayout(brls::BoxLayoutOrientation::VERTICAL);
  rightBox->setSpacing(22);
  rightBox->setWidth(200);
  rightBox->setParent(table);

  rightBox->addView(new brls::Label(brls::LabelStyle::DESCRIPTION, " "));

  auto* portrait = new brls::Image("romfs:/images/portrait.jpg");
  portrait->setScaleType(brls::ImageScaleType::SCALE);
  portrait->setHeight(200);
  portrait->setParent(rightBox);
  rightBox->addView(portrait);
  auto* portraitText = new brls::Label(brls::LabelStyle::SMALL, "Author: Nadrino", true);
  portraitText->setHorizontalAlign(NVG_ALIGN_CENTER);
  rightBox->addView(portraitText);

  table->addView(leftBox);
  table->addView(rightBox);

  this->addView(table);

  this->addView(new brls::Header("Remerciements"));
  auto* links = new brls::Label(
    brls::LabelStyle::SMALL,
    "\uE017  FastModManager is powered by Borealis & based on Nadrino's SimpleModManager\n" \
         "\uE017  Special thanks to Nadrino and the RetroNX team\n",
    true
  );
  this->addView(links);

  LogInfo << "About tab built." << std::endl;
}
