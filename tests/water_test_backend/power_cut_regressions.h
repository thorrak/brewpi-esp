// Power is cut after a chosen file removal; a second process then boots from
// the files that were left. Every case uses the production cleanup and recovery.
size_t storedFiles() {
  return std::distance(std::filesystem::directory_iterator(Native::root), std::filesystem::directory_iterator{});
}
int requestedCut(const std::string &scenario) {
  return std::atoi(scenario.c_str() + scenario.find_first_of("0123456789"));
}
void submitAndRequestResume() {
  start();
  finishEligibleStopped();
  submit();
  JsonDocument release;
  std::string error;
  assert(WaterTest::requestResume(release, error));
}
void cutPowerDuringCleanup(int removals) {
  submitAndRequestResume();
  // Leave everything a cleanup can ever have to delete, including a journal
  // whose first removal failed and abandoned temporary files.
  const char *paths[] = {WaterTest::journalPath, WaterTest::manifestPath, WaterTest::finishPath,
                         WaterTest::receiptPath, WaterTest::resumedPath, WaterTest::reservePath,
                         WaterTest::controllerOnePath, WaterTest::controllerTwoPath, "/water-test-boots.json"};
  for (const char *path : paths) {
    if (!fs_exists(path))
      writeFile(path, "leftover");
    writeFile((std::string(path) + ".tmp").c_str(), "leftover");
  }
  assert(storedFiles() == 18);
  Native::removalsBeforePowerCut = removals;
  try {
    WaterTest::tick();
  } catch (const Native::PowerCut &) {
    assert(storedFiles() == size_t(18 - removals));
    return;
  }
  assert(false);
}
// The deletion order used by earlier firmware removed the journal and manifest
// first, then the receipt and resume record, then the controller results.
void interruptOldCleanup(const std::string &scenario) {
  submitAndRequestResume();
  writeFile(WaterTest::controllerOnePath, "saved controller results");
  writeFile(WaterTest::controllerTwoPath, "saved controller results");
  assert(fs_remove(WaterTest::manifestPath) && !fs_exists(WaterTest::journalPath));
  if (scenario == "old_cleanup_no_receipt_before_reboot")
    assert(fs_remove(WaterTest::receiptPath));
  else if (scenario == "old_cleanup_no_resume_before_reboot")
    assert(fs_remove(WaterTest::resumedPath));
  else if (scenario == "old_cleanup_damaged_receipt_before_reboot")
    writeFile(WaterTest::receiptPath, "invalid");
  else if (scenario == "old_cleanup_other_receipt_before_reboot") {
    JsonDocument receipt;
    receipt["test_id"] = "00000000-0000-4000-8000-000000000000";
    receipt["submitted"] = true;
    assert(WaterTest::saveDocument(WaterTest::receiptPath, receipt));
  } else
    assert(scenario == "old_cleanup_proven_before_reboot");
}
void verifyReleasedAndRestart() {
  assert(!WaterTest::controlOwned() && !WaterTest::recoveryBlocked && !WaterTest::startupHold);
  // Normal control keeps its loaded settings and its outputs from the first tick.
  tempControl.cooler->setActive(true);
  WaterTest::tick();
  assert(WaterTest::physicalPump() && tempControl.cs.mode == 'b' && Native::resumes == 0);
  tempControl.cooler->setActive(false);
  fresh(2);
  JsonDocument state;
  WaterTest::status(state);
  assert(state["control_owned"] == false && state["can_start"] == true);
  start(); // Also requires every leftover to be gone.
}
// Damage a finished recording whose manifest still loads, with or without a
// resume saved before the restart.
void damageRecording(const std::string &scenario) {
  start();
  finishEligibleStopped();
  if (scenario.find("_held_") == std::string::npos) {
    JsonDocument release;
    std::string error;
    assert(WaterTest::requestResume(release, error));
    WaterTest::tick();
    assert(!WaterTest::controlOwned());
  }
  if (scenario.find("_journal_lost_") != std::string::npos)
    assert(fs_remove(WaterTest::journalPath));
  else if (scenario.find("_journal_changed_") != std::string::npos)
    writeFile(WaterTest::journalPath, "changed after completion");
  else if (scenario.find("_finish_") != std::string::npos)
    writeFile(WaterTest::finishPath, "invalid");
  else if (scenario.find("_boot_") != std::string::npos) {
    WaterTest::manifest["acquisition"]["recording_boot_id"] = "short";
    assert(WaterTest::saveDocument(WaterTest::manifestPath, WaterTest::manifest));
  } else
    assert(false);
  if (scenario.find("_other_resume_") != std::string::npos) {
    JsonDocument resumed;
    resumed["test_id"] = "00000000-0000-4000-8000-000000000000";
    resumed["resumed"] = true;
    assert(WaterTest::saveDocument(WaterTest::resumedPath, resumed));
  }
}
void verifyDamagedRecordingProtected() {
  const auto files = storedFiles();
  assert(WaterTest::recoveryBlocked && !WaterTest::active() && !WaterTest::startupHold);
  fresh(Native::clock / 1e6 + 1);
  auto request = survey();
  std::string error;
  assert(!WaterTest::requestStart(request, error));
  JsonDocument state;
  WaterTest::status(state);
  assert(state["can_start"] == false && state["upload_status"] == "error");
  assert(!state["upload_error"].as<std::string>().empty());
  WaterTest::startBackgroundServices();
  WaterTest::tick();
  assert(Native::taskCreates == 0 && Native::payloads.empty() && storedFiles() == files);
}
void verifyDamagedReleased() {
  assert(!WaterTest::controlOwned());
  assert(WaterTest::reason.find("held off") == std::string::npos);
  tempControl.cooler->setActive(true);
  verifyDamagedRecordingProtected();
  assert(WaterTest::physicalPump() && tempControl.cs.mode == 'b' && Native::resumes == 0);
}
void verifyDamagedHeld() {
  assert(WaterTest::controlOwned());
  tempControl.cooler->setActive(true);
  tempControl.cs.beerSetting = 1;
  verifyDamagedRecordingProtected();
  assert(!WaterTest::physicalPump() && tempControl.cs.mode == 'o');
  JsonDocument release;
  std::string error;
  assert(WaterTest::requestResume(release, error));
  WaterTest::tick();
  assert(!WaterTest::controlOwned() && Native::resumes == 1);
  assert(tempControl.cs.mode == 'b' && tempControl.cs.beerSetting == 10000);
  verifyDamagedRecordingProtected();
}
// Cut power inside the real start sequence, while the metadata reserve (first
// sync) or the manifest (second sync) is being written.
void cutPowerDuringStartup(int syncs) {
  fresh(2);
  auto request = survey();
  std::string error;
  assert(WaterTest::requestStart(request, error));
  Native::fsyncHook = [&syncs] {
    if (--syncs == 0)
      throw Native::PowerCut{};
  };
  try {
    WaterTest::tick();
  } catch (const Native::PowerCut &) {
    assert(!WaterTest::active() && tempControl.pump.edges.empty());
    assert(std::filesystem::file_size(Native::root + WaterTest::journalPath) == 0);
    assert(!fs_exists(WaterTest::manifestPath));
    WaterTest::program.releaseHistory(); // RAM does not outlive the power cut.
    return;
  }
  assert(false);
}
void verifyStartupHeld() {
  assert(WaterTest::startupHold && WaterTest::controlOwned() && !WaterTest::owned && !WaterTest::active());
  // Settings load after recovery and must survive the hold.
  tempControl.cs.beerSetting = 4321;
  tempControl.cooler->setActive(true);
  WaterTest::tick();
  assert(!WaterTest::physicalPump() && !WaterTest::physicalHeat() && Native::resumes == 0);
  tempControl.pump.edges.clear();
  JsonDocument state;
  WaterTest::status(state);
  assert(state["startup_interrupted"] == true && state["can_resume"] == true);
  assert(state["can_start"] == false); // No probe reading yet: resume needs no preflight.
}
void resumeInterruptedStartup() {
  JsonDocument release;
  std::string error;
  assert(WaterTest::requestResume(release, error));
  assert(WaterTest::controlOwned()); // The control loop makes the handoff.
  fresh(2);
  assert(!WaterTest::controlOwned() && Native::resumes == 1);
  assert(tempControl.cs.mode == 'b' && tempControl.cs.beerSetting == 4321);
  assert(tempControl.pump.edges.empty() && tempControl.heat.edges.empty());
  assert(storedFiles() == 0);
  JsonDocument state;
  WaterTest::status(state);
  assert(state["startup_interrupted"] == false && state["control_owned"] == false);
  assert(state["can_resume"] == false && state["can_start"] == true && state["upload_status"] == "idle");
  assert(!WaterTest::requestResume(release, error));
}
void verifyStartupResume(const std::string &scenario) {
  verifyStartupHeld();
  JsonDocument release;
  std::string error;
  auto request = survey();
  if (scenario == "startup_resume_refusals_after_reboot") {
    Native::removeFailurePath = WaterTest::journalPath;
    assert(!WaterTest::requestResume(release, error) && !error.empty());
    WaterTest::tick();
    assert(WaterTest::startupHold && WaterTest::controlOwned() && Native::resumes == 0);
    Native::removeFailurePath.clear();
    fresh(2);
    assert(WaterTest::requestStart(request, error));
    assert(!WaterTest::requestResume(release, error));
    WaterTest::tick();
    assert(WaterTest::active() && !WaterTest::startupHold);
    assert(!WaterTest::requestResume(release, error));
    WaterTest::tick();
    assert(WaterTest::active() && WaterTest::controlOwned() && Native::resumes == 0);
  } else if (scenario == "startup_resume_race_after_reboot") {
    fresh(2);
    assert(WaterTest::requestResume(release, error));
    // A test accepted here would lose control to the resume still in the queue.
    assert(!WaterTest::requestStart(request, error));
    WaterTest::tick();
    assert(!WaterTest::controlOwned() && !WaterTest::active() && Native::resumes == 1);
  } else if (scenario == "startup_resume_failed_start_after_reboot") {
    extendedSettings.glycol = false;
    fresh(2);
    assert(WaterTest::requestStart(request, error));
    WaterTest::tick();
    assert(!WaterTest::active() && WaterTest::startupHold && storedFiles() == 0);
    extendedSettings.glycol = true;
    resumeInterruptedStartup();
  } else if (scenario.rfind("startup_resume_cut_", 0) == 0) {
    Native::removalsBeforePowerCut = requestedCut(scenario);
    try {
      WaterTest::requestResume(release, error);
    } catch (const Native::PowerCut &) {
      assert(WaterTest::controlOwned() && Native::resumes == 0);
      return;
    }
    assert(false);
  } else {
    assert(scenario == "startup_resume_after_reboot");
    resumeInterruptedStartup();
  }
}
bool powerCutRegression(const std::string &scenario) {
  if (scenario == "cleanup_cut_after_reboot")
    verifyReleasedAndRestart();
  else if (scenario.rfind("cleanup_cut_", 0) == 0)
    cutPowerDuringCleanup(requestedCut(scenario));
  else if (scenario.rfind("old_cleanup_", 0) == 0)
    interruptOldCleanup(scenario);
  else if (scenario.rfind("startup_cut_", 0) == 0)
    cutPowerDuringStartup(requestedCut(scenario));
  else if (scenario.rfind("startup_resume_", 0) == 0)
    verifyStartupResume(scenario);
  else if (scenario == "damaged_released_after_reboot")
    verifyDamagedReleased();
  else if (scenario == "damaged_held_after_reboot")
    verifyDamagedHeld();
  else if (scenario.rfind("damaged_", 0) == 0)
    damageRecording(scenario);
  else
    return false;
  return true;
}
