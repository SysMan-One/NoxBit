#define AppVendor 		"NoxBit"
#define AppName 		"NoxBit"
#define AppPublisher 	"NoxBit"
#define AppURL 			"https://noxbit.com"
#define AppSupportURL 	"https://noxbit.com/#contacts"
#define AppUpdatesURL 	"https://noxbit.com/#download"
#define AppID 			"{B4F34ABD-3329-4F24-9B0A-23E58A682418}"
#define AnonUID			"999"
#define AnonPWD			"KuC1w0n"

// a.b.c.d:
//	a - major version
//	b - minor version
//  c - build number (2 digits - year, 3 digits - day number)
//  d - revision number
#define Version 		"0.9.16337.0"
#define Version2 		"0_9_16337_0"

[Setup]
AppName							={#AppName}
AppVerName						={#AppName}
AppPublisher					={#AppPublisher}
AppPublisherURL					={#AppURL}
AppSupportURL					={#AppSupportURL}
AppUpdatesURL					={#AppUpdatesURL}
AppID							={{#AppID}

PrivilegesRequired				=admin
DefaultDirName					={pf}\{#AppName}
UninstallDisplayIcon			={app}\NoxBit.ico
DefaultGroupName				={#AppName}
OutputBaseFilename				=noxbit-setup_{#Version2}
DisableWelcomePage				=false
DisableDirPage					=false
DisableProgramGroupPage			=false
ArchitecturesInstallIn64BitMode	=x64

VersionInfoCopyright			={#AppVendor}
VersionInfoProductName			={#AppName}
VersionInfoVersion				={#Version}
VersionInfoCompany				={#AppVendor}
VersionInfoProductVersion		={#Version}
AppCopyright					=Copyright © 2015-2016 NoxBit
SetupLogging					=true

[Files]
// Binaries for x86 platform: 
Source: x86\msvcp100.dll; DestDir: {app}; Check: not Is64BitInstallMode
Source: x86\msvcr100.dll; DestDir: {app}; Check: not Is64BitInstallMode
Source: x86\STM-Service.exe; DestDir: {app}; Check: not Is64BitInstallMode
Source: x86\STM-Downloader.exe; DestDir: {app}; Check: not Is64BitInstallMode
Source: x86\STM-Agent.exe; DestDir: {app}; Check: not Is64BitInstallMode
Source: x86\STM-Hypervisor.exe; DestDir: {app}; Check: not Is64BitInstallMode
Source: x86\STM-Movie.exe; DestDir: {app}; Check: not Is64BitInstallMode
Source: x86\STM-Tray.exe; DestDir: {app}; Check: not Is64BitInstallMode
// Binaries for x64 platform: 
Source: x64\msvcp100.dll; DestDir: {app}; Check: Is64BitInstallMode
Source: x64\msvcr100.dll; DestDir: {app}; Check: Is64BitInstallMode
Source: x64\STM-Service.exe; DestDir: {app}; Check: Is64BitInstallMode
Source: x64\STM-Hypervisor.exe; DestDir: {app}; Check: Is64BitInstallMode
Source: x64\STM-Downloader.exe; DestDir: {app}; Check: Is64BitInstallMode
Source: x64\STM-Agent.exe; DestDir: {app}; Check: Is64BitInstallMode
Source: x64\STM-Movie.exe; DestDir: {app}; Check: Is64BitInstallMode
Source: x64\STM-Tray.exe; DestDir: {app}; Check: Is64BitInstallMode
// Others: 
Source: NoxBit.ico; DestDir: {app}
Source: {#AppName}.url; DestDir: {app}
Source: Output\noxbit-update.exe; DestDir: {app}

[Run]
// Launch service: 
Filename: {app}\STM-Service.exe; Parameters: -install; Flags: runhidden
Filename: {app}\STM-Service.exe; Parameters: -start; Flags: runhidden
Filename: {app}\STM-Tray.exe; Description: Run Noxbit tray; Flags: nowait
Filename: {app}\{#AppName}.url; Description: Visit {#AppName} website; Flags: postinstall shellexec nowait

//Create shedule for check updates: 
Filename: schtasks.exe; Parameters: "/CREATE /SC DAILY /ST 16:00 /TN ""{#AppName}_update_daily"" /RL HIGHEST /F /TR ""\""{app}\noxbit-update.exe\"""; Flags: runhidden
Filename: schtasks.exe; Parameters: "/CREATE /SC ONLOGON /TN ""{#AppName}_update_onlogon"" /RL HIGHEST /F /TR ""\""{app}\noxbit-update.exe\"""; Flags: runhidden

//Create firewall rules: 
Filename: {cmd}; Parameters: "/C ""netsh advfirewall firewall add rule name=\""STM-Hypervisor\"" dir=in action=allow protocol=tcp program=\""C:\\Program Files\\NoxBit\\STM-Hypervisor.exe\"" enable=yes"; Flags: runhidden
Filename: {cmd}; Parameters: "/C ""netsh advfirewall firewall add rule name=\""STM-Downloader\"" dir=in action=allow program=\""C:\\Program Files\\NoxBit\\STM-Downloader.exe\"" enable=yes"; Flags: runhidden
Filename: {cmd}; Parameters: "/C ""netsh advfirewall firewall add rule name=\""STM-Agent\"" dir=in action=allow protocol=tcp program=\""C:\\Program Files\\NoxBit\\STM-Agent.exe\"" enable=yes"; Flags: runhidden

[UninstallRun]
Filename: {cmd}; Parameters: "/C ""TASKKILL /IM STM-Tray.exe /F"; Flags: runhidden
Filename: {app}\STM-Service.exe; Parameters: -remove; Flags: runhidden
Filename: schtasks.exe; Parameters: "/DELETE /TN ""{#AppName}_update"" /F"; Flags: runhidden

[UninstallDelete]
Name: {app}\msvcp100.dll; Type: files
Name: {app}\msvcr100.dll; Type: files
Name: {app}\NoxBit.ico; Type: files
Name: {app}\STM-Service.exe; Type: files
Name: {app}\STM-Hypervisor.exe; Type: files
Name: {app}\STM-Downloader.exe; Type: files
Name: {app}\STM-Agent.exe; Type: files
Name: {app}\STM-Movie.exe; Type: files
Name: {app}\STM-Tray.exe; Type: files
Name: {app}\{#AppName}.url; Type: files
Name: {app}\noxbit-update.exe; Type: files

[Tasks]
Name: desktopicon; Description: {cm:CreateDesktopIcon}; GroupDescription: {cm:AdditionalIcons}
Name: quicklaunchicon; Description: {cm:CreateQuickLaunchIcon}; GroupDescription: {cm:AdditionalIcons}

[Icons]
Name: {group}\{#AppName} Website; Filename: {app}\{#AppName}.url; Tasks: quicklaunchicon; IconFilename: {app}\NoxBit.ico; IconIndex: 0
Name: {group}\unins000; Filename: {app}\unins000.exe; Tasks: quicklaunchicon
Name: {group}\{#AppName} Update; Filename: {app}\noxbit-update.exe; Tasks: quicklaunchicon; IconFilename: {app}\NoxBit.ico
Name: {group}\{#AppName} Tray; Filename: {app}\STM-Tray.exe; Tasks: quicklaunchicon
Name: {commondesktop}\{#AppName} Website; Filename: {app}\{#AppName}.url; Tasks: desktopicon; IconFilename: {app}\Noxbit.ico; IconIndex: 0
Name: {commondesktop}\{#AppName} Tray; Filename: {app}\STM-Tray.exe; Tasks: desktopicon; IconFilename: {app}\Noxbit.ico; IconIndex: 0
//Name: {commonstartup}\{#AppName} Tray; Filename: {app}\STM-Tray.exe

[Registry]
Root: HKLM; Subkey: Software\{#AppVendor}; ValueType: dword; ValueName: UserName; ValueData: {code:GetUserName}
Root: HKLM; Subkey: Software\{#AppVendor}; ValueType: string; ValueName: Password; ValueData: {code:GetPassword}
Root: HKLM; Subkey: Software\{#AppVendor}; ValueType: string; ValueName: Version; ValueData: {code:GetVersion}; Flags: uninsdeletevalue
Root: HKLM; Subkey: Software\{#AppVendor}; ValueType: string; ValueName: GUID; ValueData: {code:GetGUID}; Flags: createvalueifdoesntexist
Root: HKLM; Subkey: Software\{#AppVendor}; ValueType: string; ValueName: InstallPath; ValueData: {code:GetPath}; Flags: uninsdeletevalue
Root: HKLM; Subkey: Software\{#AppVendor}; ValueType: string; ValueName: CachePath; ValueData: {code:GetCachePath}; Flags: uninsdeletevalue
Root: HKLM; Subkey: Software\{#AppVendor}; ValueType: dword; ValueName: TimeUpdate; ValueData: 7; Flags: uninsdeletevalue
Root: HKLM; Subkey: Software\{#AppVendor}; ValueType: string; ValueName: log_fspec; ValueData: {code:GetLogPath}; Flags: uninsdeletevalue
// Autorun STM-Tray as Admin: 
Root: HKLM; Subkey: Software\Microsoft\Windows\CurrentVersion\Run; ValueType: string; ValueName: Noxbit Tray; ValueData: {app}\STM-Tray.exe; Flags: uninsdeletevalue
Root: HKLM; Subkey: Software\Microsoft\Windows NT\CurrentVersion\AppCompatFlags\Layers; ValueType: string; ValueName: {app}\STM-Tray.exe; ValueData: RUNASADMIN; Flags: uninsdeletevalue

[Code]
// Pages for input User Account Information of NoxBit and choose dir for saving stream cache
var
	AuthPage : TInputQueryWizardPage;
	DirPage  : TInputDirWizardPage;

	RegUid : Cardinal;
	RegPwd : String;
	RegDir : String;

type
	TGUID = record
		D1: LongWord;
		D2: Word;
		D3: Word;
		D4: array[0..7] of Byte;
end;

//
// DESCRIPTION:
//		Create custom pages
//
procedure InitializeWizard;
begin
	RegUid := 0;
	RegPwd := '';

	// Create page for entering UserName and Password from {#AppName} account
	AuthPage := CreateInputQueryPage(wpSelectTasks, '{#AppName} Account Information', 'Please enter your {#AppName} account information', 'Skip this step if you are not registered in the NoxBit');
	AuthPage.Add('UID:', False);
	AuthPage.Add('Password:', True);

	if  ( RegValueExists(HKLM, 'Software\{#AppVendor}', 'UserName') = True ) and ( RegValueExists(HKLM, 'Software\{#AppVendor}', 'Password') = True ) then
	begin
		RegQueryDWordValue(HKEY_LOCAL_MACHINE,  'Software\{#AppVendor}', 'UserName', RegUid);
		RegQueryStringValue(HKEY_LOCAL_MACHINE,  'Software\{#AppVendor}', 'Password', RegPwd);

		if ( RegUid <> {#AnonUID} ) then
		begin
			AuthPage.Values[0] := IntToStr(RegUid);
			AuthPage.Values[1] := Copy(RegPwd, 0, 10);
		end
	end

	// Create page for choose cache directory of {#AppName}
	DirPage := CreateInputDirPage(AuthPage.ID, 'Select {#AppName} cache folder', 'Where should {#AppName} cache be stored?',
			'To continue, click Next. If you would like to select a different folder, click Browse.',
			False, '');
	DirPage.Add('Cache folder');
	DirPage.Values[0] := GetTempDir();
end;

//
// DESCRIPTION:
//
//
function CoCreateGuid(var Guid : TGuid) : Integer;
external 'CoCreateGuid@ole32.dll stdcall';

function IntToHex(l : LongWord; digits : Integer) : String;
var hexchars : String;
begin
	hexchars:='0123456789ABCDEF';
	SetLength(result, digits);

	while ( digits > 0 ) do
	begin
		result[digits] := hexchars[l mod 16+1];
		l := l div 16;
		digits := digits-1;
	end;
end;


//
// DESCRIPTION:
//		Get path to log file
//
function GetLogPath(Param : String) : String;
begin
	result := GetTempDir() + 'STM-log.log';
end;

//
// DESCRIPTION:
//		Get path to cache directory
//
function GetCachePath(Param : String) : String;
begin
	result := DirPage.Values[0];
end;


//
// DESCRIPTION:
//		Get entered UserName form {#AppName} account
//
function GetUserName(Param : String) : String;
begin
	result := AuthPage.Values[0];
end;


//
// DESCRIPTION:
//		Get Password from {#AppName} account
//
function GetPassword(Param : String) : String;
begin
	// Check if user did not change password
	if ( AuthPage.Values[1] = Copy(RegPwd, 0, 10) ) then
	begin
		result := RegPwd;
	end
	else
	begin
		result := GetSHA1OfString(AuthPage.Values[0] + AuthPage.Values[1]);
	end;
end;


//
// DESCRIPTION:
//		Get Version from {#AppName}
//
function GetVersion(Param : String) : String;
begin
	result := '{#Version}';
end;


//
// DESCRIPTION:
//		Get GUID for {#AppName} instalation instance
//
function GetGUID(Param : String) : String;
var Guid : TGuid;
begin
	if CoCreateGuid(Guid)=0 then
	begin
		result:='{'+IntToHex(Guid.D1,8)+'-'+
					IntToHex(Guid.D2,4)+'-'+
					IntToHex(Guid.D3,4)+'-'+
					IntToHex(Guid.D4[0],2)+IntToHex(Guid.D4[1],2)+'-'+
					IntToHex(Guid.D4[2],2)+IntToHex(Guid.D4[3],2)+
					IntToHex(Guid.D4[4],2)+IntToHex(Guid.D4[5],2)+
					IntToHex(Guid.D4[6],2)+IntToHex(Guid.D4[7],2)+
				'}';
  end else
    result := '{00000000-0000-0000-0000-000000000000}';
end;


//
// DESCRIPTION:
//		Get installation path of {#AppName} client
//
function GetPath(Param : String) : String;
begin
	result := ExpandConstant('{app}');
end;


//
// DESCRIPTION:
//		Button Click Handler for checking entered account info by user
//
function NextButtonClick(PageID: Integer): Boolean;
begin
	// Allow continue on default
	Result := True;

	// If user clicked 'Next' button in Account page
	if ( PageID = AuthPage.ID ) then
	begin
		if ( (Length(AuthPage.Values[0]) = 0) and (Length(AuthPage.Values[1]) = 0) ) then
		begin
			AuthPage.Values[0] := '{#AnonUID}';
			AuthPage.Values[1] := '{#AnonPWD}';
			exit;
		end;

		if ( (Length(AuthPage.Values[0]) = 0) or (Length(AuthPage.Values[1]) = 0) ) then
		begin
			MsgBox('Account information is not full.', mbError, MB_OK);
			Result := False;
		end;
	end
end;

procedure CurPageChanged(CurPageID: Integer);
var
	status : Integer;
begin
	if ( CurPageID = wpInstalling ) then
	begin
		Exec(ExpandConstant('{app}') + '\STM-Service.exe', '-remove', '', SW_HIDE, ewWaitUntilTerminated, status);
	end;
end;


//
// DESCRIPTION:
// 			Check of existing {#AppName} client in the system before start install wizard
//
function InitializeSetup : Boolean;
var
	Path : String;
	ResultCode : integer;
begin
	// Allow the setup to continue initially
	Result := True;

	// Check existing {#AppName} client in System
	// 3 possible ways existing uninstaller in registry:
	//		-SOFTWARE\Microsoft\Windows\CurrentVersion\Uninstall inside CurrentUser
    //		-SOFTWARE\Microsoft\Windows\CurrentVersion\Uninstall inside LocalMachine
    //		-SOFTWARE\Wow6432Node\Microsoft\Windows\CurrentVersion\Uninstall inside LocalMachine
    //
	if	( RegQueryStringValue(HKEY_LOCAL_MACHINE,  'Software\{#AppVendor}', 'InstallPath', Path) ) then
	begin
		// Return False to prevent installation to continue
		Result := False;

		// And display a dialog for remove current version
		if MsgBox('Before installing new version you must remove currently installed {#AppName}. Do you want to remove it now?', mbConfirmation, MB_YESNO) = IDYES then
		begin

			Path := RemoveQuotes(Path);
			Path := Path + '\unins000.exe';

			// Run uninstaller
			Exec(Path, '/SILENT', '', SW_SHOW, ewWaitUntilTerminated, ResultCode);

			// If user uninstalled current StarLet-TV, allow the setup to continue
			if ( ResultCode = 0 ) then
			begin
				Result := True;
			end
			else
			begin
				Result := False;
				MsgBox('Could not perform removing installed version. Abort instalation', mbError, MB_OK);
			end
		end
	end
end;
